/*
+----------------------------------------------------------------------+
  | Copyright (c) The PHP Group                                          |
  +----------------------------------------------------------------------+
  | This source file is subject to version 3.01 of the PHP license,      |
  | that is bundled with this package in the file LICENSE, and is        |
  | available through the world-wide-web at the following url:           |
  | https://www.php.net/license/3_01.txt                                 |
  | If you did not receive a copy of the PHP license and are unable to   |
  | obtain it through the world-wide-web, please send a note to          |
  | license@php.net so we can mail you a copy immediately.               |
  +----------------------------------------------------------------------+
  | Author: Edmond                                                       |
  +----------------------------------------------------------------------+
*/

#include "shared_table.h"
#include "shared_table_arginfo.h"
#include "php_async.h"
#include "zend_atomic.h"
#include "zend_exceptions.h"
#include "zend_hrtime.h"
#include "zend_interfaces.h"
#include "ext/random/php_random.h"

#ifdef PHP_WIN32
# include <intrin.h>
#else
# include <sched.h>
#endif

/*
 * The memory is one block that lives as long as the last PHP object of the table in any
 * thread:
 *
 *     rows[0 .. buckets)              the first row of each bucket
 *     rows[buckets .. row_count)      the pool of rows for keys whose bucket is taken
 *     slices[]                        when the rows of each 256 buckets expire
 *
 * The pool has as many rows as there are buckets, so the table holds the number of rows it was
 * made for whatever their keys hash to. Memory nobody wrote to is not taken from the system.
 *
 * A row belongs to the bucket its key hashes to, and the first row of a bucket carries the
 * version of the whole bucket. An odd version is a writer at work; every write ends with a new
 * even one.
 *
 * A reader takes no lock and writes nothing it would wait for: it copies the row and keeps the copy only if
 * the version is even and did not change meanwhile. In a table that evicts it also marks the row
 * as read, once until an eviction takes the mark away. What it reads in between may be torn or may
 * belong to a row that moved to another bucket, so it follows no pointer, bounds every index
 * and length, and trusts nothing before the version is confirmed. Rows are never given back to
 * the system, so there is nothing to fall into.
 *
 * Nothing between lock and unlock may allocate, throw or call PHP code: a bailout there would
 * leave the bucket locked for good. Values are converted before and PHP values built after.
 */

/* Values of the TYPE_* constants */
#define TABLE_TYPE_INT 1
#define TABLE_TYPE_FLOAT 2
#define TABLE_TYPE_STRING 3

#define TABLE_KEY_MAX 63
#define TABLE_MIN_BUCKETS 64
#define TABLE_MAX_SIZE (1u << 30)
#define TABLE_CACHE_LINE 64
#define TABLE_READ_TRIES 64
#define TABLE_SPIN_ROUNDS 8
#define TABLE_COPY_ON_STACK 1024
#define TABLE_SLICE_BUCKETS 256
#define TABLE_NEVER INT64_MAX
/* Seconds; as nanoseconds on top of the clock they still fit int64_t */
#define TABLE_TTL_MAX 9e9
/* Rows an eviction looks at before it takes one that was read lately */
#define TABLE_EVICT_TRIES 128
/* Slices an insert into a table that evicts looks through in vain for expired rows before it evicts */
#define TABLE_EVICT_SWEEPS 2

typedef struct {
	/* Of the bucket; used in its first row only */
	zend_atomic_int version;
	/* Index of the next row of the bucket, 0 for none: row 0 is always a first row */
	uint32_t next;
	uint32_t hash;
	bool used;
	uint8_t key_len;
	/* Read or written since an eviction last came by; a hint, set without the lock */
	volatile uint8_t recent;
	char key[TABLE_KEY_MAX + 2];
	/* zend_hrtime() at which the row expires, 0 for never */
	uint64_t expires;
	/* Aligned to 8 bytes, as every column in it */
	char data[];
} table_row_t;

typedef struct {
	zend_string *name; /* persistent; never handed to PHP code, whose refcounts are not atomic */
	uint32_t type;
	uint32_t offset;
	uint32_t capacity; /* TYPE_STRING: bytes after the length */
} table_column_t;

/* An insert into a full table looks for a slice where a row may have expired, and only there goes
 * through the rows. One time for the whole table would not do: when rows expire one after another
 * it is nearly always past, and does not say where. */
typedef struct {
	/* No row of the slice expires before it */
	zend_atomic_int64 earliest;
	/* The same for the rows written since the last sweep began, which gives the next `earliest` */
	zend_atomic_int64 written;
	/* Held by a sweep; taken before the version of a bucket */
	zend_atomic_int version;
} table_slice_t;

typedef struct {
	bool evicts;
	uint32_t max_rows;
	uint32_t bucket_count;
	uint32_t row_count;
	size_t row_size;
	size_t data_size;
	size_t memory_size;
	char *memory; /* NULL until create() */
	char *rows;
	table_slice_t *slices;
	uint32_t slice_count;

	uint32_t column_count;
	table_column_t *columns;
	/* Of the hash of the keys: a client that chooses them must not choose their bucket too */
	uint64_t seed[2];

	/* Written by inserts and deletes; away from the fields above, which every access reads */
	char padding[TABLE_CACHE_LINE];
	zend_atomic_int refcount;
	zend_atomic_int used_rows;
	zend_atomic_int pool_version;
	uint32_t pool_free;   /* rows given back, linked by next; 0 for none */
	uint32_t pool_unused; /* rows from here on were never taken */
	zend_atomic_int sweep_start; /* slice to look at first */
	zend_atomic_int evict_next;  /* bucket for the next eviction to look at, modulo their number */
} shared_table_t;

/* The place of one foreach */
typedef struct {
	uint32_t position;
	zend_string *key; /* NULL past the end */
	zval row;
} table_cursor_t;

typedef struct {
	shared_table_t *table;
	/* The column names as strings of this thread, made on the first read of a whole row */
	zend_string **names;
	/* Of the methods of Iterator; a foreach has a cursor of its own */
	table_cursor_t cursor;
	zend_object std;
} table_object_t;

zend_class_entry *async_ce_shared_table = NULL;
static zend_object_handlers table_handlers;

typedef struct {
	zend_object_iterator base;
	table_cursor_t cursor;
} table_iterator_t;

#define TABLE_FROM_OBJ(object) ((table_object_t *) ((char *) (object) - offsetof(table_object_t, std)))
#define METHOD(name) PHP_METHOD(Async_SharedTable, name)

#define THIS_CREATED_TABLE(object, table) \
	table_object_t *object = TABLE_FROM_OBJ(Z_OBJ_P(ZEND_THIS)); \
	shared_table_t *table = object->table; \
	if (UNEXPECTED(table == NULL || table->memory == NULL)) { \
		zend_throw_error(NULL, "The table is not created: call create() first"); \
		RETURN_THROWS(); \
	}

///////////////////////////////////////////////////////////////////////////////
// Versions
///////////////////////////////////////////////////////////////////////////////

static zend_always_inline void table_pause(void)
{
#if defined(PHP_WIN32)
	YieldProcessor();
#elif defined(__x86_64__) || defined(__i386__)
	__builtin_ia32_pause();
#elif defined(__aarch64__)
	__asm__ __volatile__("yield");
#endif
}

/* Orders what was written before it with the writes after. */
static zend_always_inline void table_write_fence(void)
{
#if defined(PHP_WIN32)
	MemoryBarrier();
#else
	__atomic_thread_fence(__ATOMIC_RELEASE);
#endif
}

/* Orders reads only, which x86 does by itself. */
static zend_always_inline void table_read_fence(void)
{
#if defined(PHP_WIN32)
	MemoryBarrier();
#else
	__atomic_thread_fence(__ATOMIC_ACQUIRE);
#endif
}

/* zend_atomic_int_load_ex() is a locked write on Windows, which would make the readers of one key
 * wait for each other. */
static zend_always_inline int table_version(zend_atomic_int *version)
{
#if defined(PHP_WIN32)
	return (int) ReadAcquire(&version->value);
#else
	return zend_atomic_int_load_ex(version);
#endif
}

/* The same for the bounds of the slices, which every insert into a full table goes through. */
static zend_always_inline int64_t table_bound(zend_atomic_int64 *bound)
{
#if defined(PHP_WIN32)
	return (int64_t) ReadAcquire64(&bound->value);
#else
	return zend_atomic_int64_load_ex(bound);
#endif
}

/* A writer holds a version for a few copies, so a thread waits for it in place. The pauses grow,
 * which leaves the cache line to the writer when many threads want one bucket. The time slice is
 * given away when the writer seems to have lost its own. */
static void table_backoff(uint32_t *rounds)
{
	if (*rounds < TABLE_SPIN_ROUNDS) {
		for (uint32_t i = 0; i < (4u << *rounds); i++) {
			table_pause();
		}
		(*rounds)++;
		return;
	}
#ifdef PHP_WIN32
	SwitchToThread();
#else
	sched_yield();
#endif
	*rounds = 0;
}

static void table_lock(zend_atomic_int *version)
{
	uint32_t rounds = 0;

	while (true) {
		int seen = table_version(version);

		if (!(seen & 1) && zend_atomic_int_compare_exchange_ex(version, &seen, (int) ((uint32_t) seen + 1))) {
			/* The odd version must be visible before any write it covers */
			table_write_fence();
			return;
		}

		table_backoff(&rounds);
	}
}

static int table_counter_add(zend_atomic_int *counter, int by)
{
	int seen = zend_atomic_int_load_ex(counter);

	/* Unsigned: evict_next goes round */
	while (!zend_atomic_int_compare_exchange_ex(counter, &seen, (int) ((uint32_t) seen + (uint32_t) by))) {
	}

	return (int) ((uint32_t) seen + (uint32_t) by);
}

/* False when the counter is at the limit; it never goes past it. */
static bool table_counter_take(zend_atomic_int *counter, uint32_t limit)
{
	int seen = zend_atomic_int_load_ex(counter);

	do {
		if ((uint32_t) seen >= limit) {
			return false;
		}
	} while (!zend_atomic_int_compare_exchange_ex(counter, &seen, seen + 1));

	return true;
}

static void table_unlock(zend_atomic_int *version)
{
	zend_atomic_int_store_ex(version, (int) ((uint32_t) zend_atomic_int_load_ex(version) + 1));
}

///////////////////////////////////////////////////////////////////////////////
// Rows
///////////////////////////////////////////////////////////////////////////////

static zend_always_inline table_row_t *table_row(const shared_table_t *table, uint32_t index)
{
	return (table_row_t *) (table->rows + (size_t) index * table->row_size);
}

static zend_always_inline uint32_t table_row_index(const shared_table_t *table, const table_row_t *row)
{
	return (uint32_t) ((size_t) ((const char *) row - table->rows) / table->row_size);
}

static zend_always_inline uint64_t table_rotate(uint64_t value, int bits)
{
	return (value << bits) | (value >> (64 - bits));
}

static zend_always_inline void table_hash_round(uint64_t v[4])
{
	v[0] += v[1];
	v[2] += v[3];
	v[1] = table_rotate(v[1], 13) ^ v[0];
	v[3] = table_rotate(v[3], 16) ^ v[2];
	v[0] = table_rotate(v[0], 32);
	v[2] += v[1];
	v[0] += v[3];
	v[1] = table_rotate(v[1], 17) ^ v[2];
	v[3] = table_rotate(v[3], 21) ^ v[0];
	v[2] = table_rotate(v[2], 32);
}

/* SipHash-1-3 with the seed of the table. The hash PHP keeps in the string will not do: strings
 * that share all of it are easy to make, and a chain of them would outlive the request. */
static uint32_t table_hash(const shared_table_t *table, const zend_string *key)
{
	const char *bytes = ZSTR_VAL(key);
	size_t left = ZSTR_LEN(key);
	uint64_t word;
	uint64_t v[4] = {
		table->seed[0] ^ UINT64_C(0x736f6d6570736575),
		table->seed[1] ^ UINT64_C(0x646f72616e646f6d),
		table->seed[0] ^ UINT64_C(0x6c7967656e657261),
		table->seed[1] ^ UINT64_C(0x7465646279746573),
	};

	for (; left >= sizeof(word); left -= sizeof(word), bytes += sizeof(word)) {
		memcpy(&word, bytes, sizeof(word));
		v[3] ^= word;
		table_hash_round(v);
		v[0] ^= word;
	}

	word = (uint64_t) ZSTR_LEN(key) << 56;
	for (size_t i = 0; i < left; i++) {
		word |= (uint64_t) (unsigned char) bytes[i] << (8 * i);
	}

	v[3] ^= word;
	table_hash_round(v);
	v[0] ^= word;
	v[2] ^= 0xff;
	table_hash_round(v);
	table_hash_round(v);
	table_hash_round(v);

	return (uint32_t) (v[0] ^ v[1] ^ v[2] ^ v[3]);
}

static zend_always_inline table_row_t *table_bucket(const shared_table_t *table, uint32_t hash)
{
	return table_row(table, hash & (table->bucket_count - 1));
}

/* The clock is read for rows with a time to live only. */
static zend_always_inline bool table_is_alive(const table_row_t *row)
{
	const uint64_t expires = row->expires;

	return row->used && (expires == 0 || zend_hrtime() < expires);
}

static zend_always_inline bool table_has_key(const table_row_t *row, const zend_string *key, uint32_t hash)
{
	return row->hash == hash && row->key_len == ZSTR_LEN(key) && memcmp(row->key, ZSTR_VAL(key), ZSTR_LEN(key)) == 0;
}

/* Under the lock of the bucket. *vacant gets a row of the bucket the key may take, if any, and
 * *last the end of the chain. */
static table_row_t *table_find(const shared_table_t *table, table_row_t *bucket, const zend_string *key,
	uint32_t hash, table_row_t **vacant, table_row_t **last)
{
	table_row_t *row = bucket;

	while (true) {
		if (!table_is_alive(row)) {
			if (vacant != NULL && *vacant == NULL) {
				*vacant = row;
			}
		} else if (table_has_key(row, key, hash)) {
			return row;
		}

		if (row->next == 0) {
			if (last != NULL) {
				*last = row;
			}
			return NULL;
		}

		row = table_row(table, row->next);
	}
}

/* Under the lock of the bucket. The first row stays in place and only becomes vacant. */
static void table_remove(shared_table_t *table, table_row_t *bucket, table_row_t *row)
{
	row->used = false;

	if (row == bucket) {
		table_counter_add(&table->used_rows, -1);
		return;
	}

	const uint32_t index = table_row_index(table, row);
	table_row_t *previous = bucket;

	while (previous->next != index) {
		previous = table_row(table, previous->next);
	}

	previous->next = row->next;

	table_lock(&table->pool_version);
	row->next = table->pool_free;
	table->pool_free = index;
	table_unlock(&table->pool_version);

	/* Only now: an insert that takes the place must find a row in the pool */
	table_counter_add(&table->used_rows, -1);
}

static void table_lower(zend_atomic_int64 *bound, int64_t to)
{
	int64_t seen = zend_atomic_int64_load_ex(bound);

	while (to < seen && !zend_atomic_int64_compare_exchange_ex(bound, &seen, to)) {
	}
}

/* Under the lock of the bucket. */
static void table_set_expiry(shared_table_t *table, const table_row_t *bucket, table_row_t *row, uint64_t expires)
{
	row->expires = expires;

	if (expires != 0) {
		table_slice_t *slice = &table->slices[table_row_index(table, bucket) / TABLE_SLICE_BUCKETS];

		/* In this order: see the end of table_sweep() */
		table_lower(&slice->written, (int64_t) expires);
		table_lower(&slice->earliest, (int64_t) expires);
	}
}

/* Deletes the expired rows of a slice, when it may have any, or all of its rows. */
static uint32_t table_sweep(shared_table_t *table, uint32_t index, bool all)
{
	table_slice_t *slice = &table->slices[index];
	const uint32_t begin = index * TABLE_SLICE_BUCKETS;
	const uint32_t end = MIN(begin + TABLE_SLICE_BUCKETS, table->bucket_count);
	int64_t earliest = TABLE_NEVER;
	uint32_t removed = 0;

	table_lock(&slice->version);

	if (!all && zend_atomic_int64_load_ex(&slice->earliest) > (int64_t) zend_hrtime()) {
		table_unlock(&slice->version);
		return 0;
	}

	zend_atomic_int64_store_ex(&slice->written, TABLE_NEVER);

	for (uint32_t i = begin; i < end; i++) {
		table_row_t *bucket = table_row(table, i);

		/* The lock would take real memory for a bucket nobody ever locked. Whoever locks it after
		 * this look finds `written` reset, as after the lock below. The version comes back to 0
		 * after 2^31 writes, so it does not tell alone. */
		if (table_version(&bucket->version) == 0 && !bucket->used && bucket->next == 0) {
			continue;
		}

		table_lock(&bucket->version);

		for (table_row_t *row = bucket; row != NULL;) {
			table_row_t *next = row->next != 0 ? table_row(table, row->next) : NULL;

			if (row->used && (all || !table_is_alive(row))) {
				table_remove(table, bucket, row);
				removed++;
			} else if (row->used && row->expires != 0) {
				earliest = MIN(earliest, (int64_t) row->expires);
			}

			row = next;
		}

		table_unlock(&bucket->version);
	}

	/* `earliest` stays in the past until here, so that other inserts wait for this sweep instead of
	 * refusing. A writer that lowered it just before the store had lowered `written` first. */
	zend_atomic_int64_store_ex(&slice->earliest, earliest);
	table_lower(&slice->earliest, zend_atomic_int64_load_ex(&slice->written));

	table_unlock(&slice->version);

	return removed;
}

static zend_always_inline void table_mark_recent(const shared_table_t *table, table_row_t *row)
{
	/* Looked at first: a write would take the cache line from the other readers of the row */
	if (table->evicts && !row->recent) {
		row->recent = 1;
	}
}

/* Deletes one row that was not used since the last time this came by, or is expired. The hand goes
 * round the buckets and is shared by all threads, so each looks at other rows. */
static bool table_evict(shared_table_t *table)
{
	uint32_t tries = 0;

	/* Every bucket is met within one round, and a full table has a row in some of them */
	for (uint32_t i = 0; i < table->bucket_count; i++) {
		const uint32_t index = (uint32_t) table_counter_add(&table->evict_next, 1) & (table->bucket_count - 1);
		table_row_t *bucket = table_row(table, index);

		if (!bucket->used && bucket->next == 0) {
			continue;
		}

		table_lock(&bucket->version);

		for (table_row_t *row = bucket; row != NULL; row = row->next != 0 ? table_row(table, row->next) : NULL) {
			if (!row->used) {
				continue;
			}

			if (!row->recent || !table_is_alive(row) || ++tries >= TABLE_EVICT_TRIES) {
				table_remove(table, bucket, row);
				table_unlock(&bucket->version);
				return true;
			}

			row->recent = 0;
		}

		table_unlock(&bucket->version);
	}

	return false;
}

/* For an insert that found the table full. True when it is worth another try. */
static bool table_make_room(shared_table_t *table)
{
	const int64_t now = (int64_t) zend_hrtime();
	uint32_t index = (uint32_t) zend_atomic_int_load_ex(&table->sweep_start);
	uint32_t in_vain = 0;

	for (uint32_t i = 0; i < table->slice_count; i++) {
		if (table_bound(&table->slices[index].earliest) <= now) {
			/* With a row to evict at hand there is no reason to wait for the sweep of another thread */
			const bool busy = table->evicts && (table_version(&table->slices[index].version) & 1);

			if (!busy && table_sweep(table, index, false) > 0) {
				zend_atomic_int_store_ex(&table->sweep_start, (int) index);
				return true;
			}

			in_vain++;
		}

		index = index + 1 < table->slice_count ? index + 1 : 0;

		/* Many bounds may be too early at once, when most rows were renewed. The next inserts go on
		 * from here. */
		if (table->evicts && in_vain == TABLE_EVICT_SWEEPS) {
			zend_atomic_int_store_ex(&table->sweep_start, (int) index);
			break;
		}
	}

	/* Another thread may have made the room */
	if ((uint32_t) zend_atomic_int_load_ex(&table->used_rows) < table->max_rows) {
		return true;
	}

	if (!table->evicts) {
		return false;
	}

	/* A round that found only recent rows took their marks away */
	if (!table_evict(table)) {
		table_evict(table);
	}

	return true;
}

/* Under the lock of the bucket. NULL when the table is full. */
static table_row_t *table_insert(shared_table_t *table, const zend_string *key, uint32_t hash,
	table_row_t *vacant, table_row_t *last)
{
	table_row_t *row = vacant;

	/* An expired row is still counted */
	if ((row == NULL || !row->used) && UNEXPECTED(!table_counter_take(&table->used_rows, table->max_rows))) {
		return NULL;
	}

	if (row == NULL) {
		table_lock(&table->pool_version);
		uint32_t index = table->pool_free;
		if (index != 0) {
			table->pool_free = table_row(table, index)->next;
		} else {
			index = table->pool_unused++;
		}
		table_unlock(&table->pool_version);

		ZEND_ASSERT(index < table->row_count);
		row = table_row(table, index);
		row->next = 0;
		last->next = index;
	}

	row->hash = hash;
	row->key_len = (uint8_t) ZSTR_LEN(key);
	memcpy(row->key, ZSTR_VAL(key), ZSTR_LEN(key));
	/* Of a string the length is enough, and its bytes may be many */
	for (uint32_t i = 0; i < table->column_count; i++) {
		const table_column_t *column = &table->columns[i];
		memset(row->data + column->offset, 0, column->type == TABLE_TYPE_STRING ? sizeof(uint32_t) : sizeof(double));
	}
	row->expires = 0;
	row->recent = 0;
	row->used = true;

	return row;
}

///////////////////////////////////////////////////////////////////////////////
// Lifetime
///////////////////////////////////////////////////////////////////////////////

static void table_release(shared_table_t *table)
{
	if (table_counter_add(&table->refcount, -1) != 0) {
		return;
	}

	for (uint32_t i = 0; i < table->column_count; i++) {
		zend_string_release(table->columns[i].name);
	}

	pefree(table->columns, 1);
	free(table->memory);
	pefree(table, 1);
}

static void table_cursor_reset(table_cursor_t *cursor)
{
	if (cursor->key != NULL) {
		zend_string_release(cursor->key);
		cursor->key = NULL;
	}

	zval_ptr_dtor(&cursor->row);
	ZVAL_UNDEF(&cursor->row);
}

static zend_object *table_create_object(zend_class_entry *ce)
{
	table_object_t *object = zend_object_alloc(sizeof(table_object_t), ce);

	zend_object_std_init(&object->std, ce);
	object_properties_init(&object->std, ce);

	return &object->std;
}

static void table_free_object(zend_object *std)
{
	table_object_t *object = TABLE_FROM_OBJ(std);

	table_cursor_reset(&object->cursor);

	if (object->names != NULL) {
		for (uint32_t i = 0; i < object->table->column_count; i++) {
			zend_string_release(object->names[i]);
		}
		efree(object->names);
	}

	if (object->table != NULL) {
		table_release(object->table);
	}

	zend_object_std_dtor(std);
}

/* The object of another thread shares the memory; only the names and the foreach are its own. */
static zend_object *table_transfer_object(zend_object *std, zend_async_thread_transfer_ctx_t *ctx,
	zend_object_transfer_kind_t kind, zend_object_transfer_default_fn default_fn)
{
	shared_table_t *table = TABLE_FROM_OBJ(std)->table;

	if (kind == ZEND_OBJECT_TRANSFER_RELEASE) {
		if (table != NULL) {
			table_release(table);
		}
		return NULL;
	}

	if (kind == ZEND_OBJECT_TRANSFER && (table == NULL || table->memory == NULL)) {
		ctx->error = "Cannot transfer an Async\\SharedTable between threads before create()";
		return NULL;
	}

	zend_object *copy = default_fn(std, ctx, kind == ZEND_OBJECT_TRANSFER ? sizeof(table_object_t) : 0);

	if (EXPECTED(copy != NULL)) {
		/* The shell in transit and every object loaded from it hold a reference each */
		table_counter_add(&table->refcount, 1);
		TABLE_FROM_OBJ(copy)->table = table;
	}

	return copy;
}

///////////////////////////////////////////////////////////////////////////////
// Values
///////////////////////////////////////////////////////////////////////////////

static const table_column_t *table_find_column(const shared_table_t *table, const zend_string *name)
{
	for (uint32_t i = 0; i < table->column_count; i++) {
		if (zend_string_equals(table->columns[i].name, name)) {
			return &table->columns[i];
		}
	}

	return NULL;
}

/* NULL with an exception */
static const table_column_t *table_require_column(const shared_table_t *table, const zend_string *name)
{
	const table_column_t *column = name != NULL ? table_find_column(table, name) : NULL;

	if (UNEXPECTED(column == NULL)) {
		zend_value_error("Column \"%s\" does not exist", name != NULL ? ZSTR_VAL(name) : "");
	}

	return column;
}

static bool table_check_key(const zend_string *key)
{
	if (EXPECTED(ZSTR_LEN(key) > 0 && ZSTR_LEN(key) <= TABLE_KEY_MAX)) {
		return true;
	}

	zend_argument_value_error(1, "must be between 1 and %d bytes long", TABLE_KEY_MAX);
	return false;
}

/* Of table_write(): the row keeps its time to live, or has none when it is new */
#define TABLE_KEEP_EXPIRY UINT64_MAX

/* 0 for no limit. False with an exception. */
static bool table_expiry(double ttl, uint32_t arg_num, uint64_t *expires)
{
	*expires = 0;

	if (ttl == 0) {
		return true;
	}

	if (UNEXPECTED(!(ttl > 0))) {
		zend_argument_value_error(arg_num, "must be greater than or equal to 0");
		return false;
	}

	/* Centuries are no limit */
	if (ttl < TABLE_TTL_MAX) {
		*expires = zend_hrtime() + (uint64_t) (ttl * ZEND_NANO_IN_SEC);
	}

	return true;
}

/* Values converted and checked before the lock is taken: a conversion may run PHP code. */
typedef struct {
	uint32_t count;
	struct {
		const table_column_t *column;
		zend_string *string;
		union {
			zend_long lval;
			double dval;
		};
	} items[];
} table_values_t;

static void table_values_free(table_values_t *values)
{
	for (uint32_t i = 0; i < values->count; i++) {
		if (values->items[i].string != NULL) {
			zend_string_release(values->items[i].string);
		}
	}

	efree(values);
}

/* NULL with an exception */
static table_values_t *table_values_new(const shared_table_t *table, HashTable *array)
{
	table_values_t *values = safe_emalloc(
		zend_hash_num_elements(array), sizeof(values->items[0]), sizeof(table_values_t));
	zend_string *name;
	zval *value;

	values->count = 0;
	/* A conversion may drop the last reference to the array */
	GC_TRY_ADDREF(array);

	ZEND_HASH_FOREACH_STR_KEY_VAL(array, name, value) {
		const table_column_t *column = table_require_column(table, name);

		if (UNEXPECTED(column == NULL)) {
			break;
		}

		const uint32_t i = values->count++;
		values->items[i].column = column;
		values->items[i].string = NULL;

		if (column->type == TABLE_TYPE_INT) {
			values->items[i].lval = zval_get_long(value);
		} else if (column->type == TABLE_TYPE_FLOAT) {
			values->items[i].dval = zval_get_double(value);
		} else {
			values->items[i].string = zval_get_string(value);

			if (UNEXPECTED(ZSTR_LEN(values->items[i].string) > column->capacity)) {
				zend_value_error("Column \"%s\" holds up to %" PRIu32 " bytes, %zu given",
					ZSTR_VAL(name), column->capacity, ZSTR_LEN(values->items[i].string));
			}
		}

		if (UNEXPECTED(EG(exception) != NULL)) {
			break;
		}
	} ZEND_HASH_FOREACH_END();

	if (!(GC_FLAGS(array) & GC_IMMUTABLE) && GC_DELREF(array) == 0) {
		zend_array_destroy(array);
	}

	if (UNEXPECTED(EG(exception) != NULL)) {
		table_values_free(values);
		return NULL;
	}

	return values;
}

static void table_values_write(const table_values_t *values, table_row_t *row)
{
	for (uint32_t i = 0; i < values->count; i++) {
		char *data = row->data + values->items[i].column->offset;
		const zend_string *string = values->items[i].string;

		if (string != NULL) {
			const uint32_t length = (uint32_t) ZSTR_LEN(string);
			memcpy(data, &length, sizeof(length));
			memcpy(data + sizeof(length), ZSTR_VAL(string), length);
		} else {
			/* Both numbers take 8 bytes */
			memcpy(data, &values->items[i].lval, sizeof(double));
		}
	}
}

static bool table_values_match(const table_values_t *values, const table_row_t *row)
{
	for (uint32_t i = 0; i < values->count; i++) {
		const table_column_t *column = values->items[i].column;
		const char *data = row->data + column->offset;
		const zend_string *string = values->items[i].string;

		if (string != NULL) {
			uint32_t length;
			memcpy(&length, data, sizeof(length));
			if (length != ZSTR_LEN(string) || memcmp(data + sizeof(length), ZSTR_VAL(string), length) != 0) {
				return false;
			}
		} else if (column->type == TABLE_TYPE_FLOAT) {
			double number;
			memcpy(&number, data, sizeof(number));
			if (number != values->items[i].dval) {
				return false;
			}
		} else if (memcmp(data, &values->items[i].lval, sizeof(zend_long)) != 0) {
			return false;
		}
	}

	return true;
}

static void table_value_to_zval(const table_column_t *column, const char *data, zval *result)
{
	if (column->type == TABLE_TYPE_INT) {
		zend_long number;
		memcpy(&number, data, sizeof(number));
		ZVAL_LONG(result, number);
	} else if (column->type == TABLE_TYPE_FLOAT) {
		double number;
		memcpy(&number, data, sizeof(number));
		ZVAL_DOUBLE(result, number);
	} else {
		uint32_t length;
		memcpy(&length, data, sizeof(length));
		ZVAL_STRINGL_FAST(result, data + sizeof(length), length);
	}
}

/* `data` is a private copy of a row's columns. */
static void table_data_to_array(table_object_t *object, const char *data, zval *result)
{
	const shared_table_t *table = object->table;

	if (object->names == NULL) {
		object->names = safe_emalloc(table->column_count, sizeof(zend_string *), 0);
		for (uint32_t i = 0; i < table->column_count; i++) {
			const zend_string *name = table->columns[i].name;
			object->names[i] = zend_string_init(ZSTR_VAL(name), ZSTR_LEN(name), false);
			zend_string_hash_val(object->names[i]);
		}
	}

	array_init_size(result, table->column_count);
	zend_hash_real_init_mixed(Z_ARRVAL_P(result));

	for (uint32_t i = 0; i < table->column_count; i++) {
		zval value;
		table_value_to_zval(&table->columns[i], data + table->columns[i].offset, &value);
		zend_hash_add_new(Z_ARRVAL_P(result), object->names[i], &value);
	}
}

///////////////////////////////////////////////////////////////////////////////
// Reading
///////////////////////////////////////////////////////////////////////////////

/* A read takes one column out of a row, or all of them when column is NULL. */
static zend_always_inline size_t table_copy_size(const shared_table_t *table, const table_column_t *column)
{
	if (column == NULL) {
		return table->data_size;
	}

	return column->type == TABLE_TYPE_STRING ? sizeof(uint32_t) + column->capacity : sizeof(double);
}

static zend_always_inline void table_copy_column(const table_column_t *column, char *to, const char *from)
{
	if (column->type != TABLE_TYPE_STRING) {
		memcpy(to, from, sizeof(double));
		return;
	}

	/* The length may be torn: the version is checked after the copy */
	uint32_t length;
	memcpy(&length, from, sizeof(length));
	length = MIN(length, column->capacity);
	memcpy(to, &length, sizeof(length));
	memcpy(to + sizeof(length), from + sizeof(length), length);
}

/* Strings are copied up to their length: a column is often much larger than what it holds. */
static zend_always_inline void table_copy_row(
	const shared_table_t *table, const table_column_t *column, char *to, const table_row_t *row)
{
	if (column != NULL) {
		table_copy_column(column, to, row->data + column->offset);
		return;
	}

	for (uint32_t i = 0; i < table->column_count; i++) {
		const uint32_t offset = table->columns[i].offset;
		table_copy_column(&table->columns[i], to + offset, row->data + offset);
	}
}

/* Copies what the caller wants out of the row of a key without taking the lock. `to` NULL asks
 * only whether the row is there; `expires` gets the end of its life. */
static bool table_read(const shared_table_t *table, zend_string *key, const table_column_t *column,
	char *to, uint64_t *expires)
{
	const uint32_t hash = table_hash(table, key);
	table_row_t *bucket = table_bucket(table, hash);
	uint32_t rounds = 0;

	for (uint32_t tries = 0; tries < TABLE_READ_TRIES; tries++) {
		const int version = table_version(&bucket->version);

		if (UNEXPECTED(version & 1)) {
			table_backoff(&rounds);
			continue;
		}

		table_row_t *row = bucket;
		bool found = false;

		/* A chain read while it changes may lead anywhere in the table, in a circle too */
		for (uint32_t steps = 0; steps <= table->row_count; steps++) {
			if (table_has_key(row, key, hash) && table_is_alive(row)) {
				found = true;
				if (to != NULL) {
					table_copy_row(table, column, to, row);
				}
				if (expires != NULL) {
					*expires = row->expires;
				}
				break;
			}

			const uint32_t next = row->next;

			if (next == 0 || UNEXPECTED(next >= table->row_count)
				|| UNEXPECTED((steps & 15) == 15 && table_version(&bucket->version) != version)) {
				break;
			}

			row = table_row(table, next);
		}

		table_read_fence();

		if (EXPECTED(table_version(&bucket->version) == version)) {
			if (found) {
				table_mark_recent(table, row);
			}

			return found;
		}
	}

	/* Writers follow each other too closely: wait in line with them */
	table_lock(&bucket->version);
	table_row_t *row = table_find(table, bucket, key, hash, NULL, NULL);
	if (row != NULL) {
		table_mark_recent(table, row);
		if (to != NULL) {
			table_copy_row(table, column, to, row);
		}
		if (expires != NULL) {
			*expires = row->expires;
		}
	}
	table_unlock(&bucket->version);

	return row != NULL;
}

///////////////////////////////////////////////////////////////////////////////
// Writing
///////////////////////////////////////////////////////////////////////////////

typedef enum {
	TABLE_SET,    /* insert or write */
	TABLE_ADD,    /* insert only */
	TABLE_UPDATE, /* write only */
} table_write_mode_t;

static bool table_write(shared_table_t *table, zend_string *key, const table_values_t *values,
	const table_values_t *expected, table_write_mode_t mode, uint64_t expires)
{
	const uint32_t hash = table_hash(table, key);
	table_row_t *bucket = table_bucket(table, hash);

	while (true) {
		table_row_t *vacant = NULL, *last = NULL;
		bool written = false, full = false;

		table_lock(&bucket->version);
		table_row_t *row = table_find(table, bucket, key, hash, &vacant, &last);

		if (row != NULL) {
			/* Not for cmpset(): it also ends a write in two steps, and that would make every row
			 * written so look used although nobody asked for it yet. */
			if (expected == NULL) {
				table_mark_recent(table, row);
			}

			written = mode != TABLE_ADD && (expected == NULL || table_values_match(expected, row));
		} else if (mode != TABLE_UPDATE) {
			row = table_insert(table, key, hash, vacant, last);
			written = row != NULL;
			full = !written;
		}

		if (written) {
			table_values_write(values, row);
			if (expires != TABLE_KEEP_EXPIRY) {
				table_set_expiry(table, bucket, row, expires);
			}
		}

		table_unlock(&bucket->version);

		if (!full || !table_make_room(table)) {
			return written;
		}
	}
}

static bool table_delete(shared_table_t *table, zend_string *key, const table_values_t *expected,
	const table_column_t *column, char *to)
{
	const uint32_t hash = table_hash(table, key);
	table_row_t *bucket = table_bucket(table, hash);

	table_lock(&bucket->version);
	table_row_t *row = table_find(table, bucket, key, hash, NULL, NULL);
	const bool found = row != NULL && (expected == NULL || table_values_match(expected, row));

	if (found) {
		if (to != NULL) {
			table_copy_row(table, column, to, row);
		}
		table_remove(table, bucket, row);
	}

	table_unlock(&bucket->version);

	return found;
}

///////////////////////////////////////////////////////////////////////////////
// Methods
///////////////////////////////////////////////////////////////////////////////

METHOD(__construct)
{
	zend_long size;

	ZEND_PARSE_PARAMETERS_START(1, 1)
		Z_PARAM_LONG(size)
	ZEND_PARSE_PARAMETERS_END();

	table_object_t *object = TABLE_FROM_OBJ(Z_OBJ_P(ZEND_THIS));

	if (UNEXPECTED(object->table != NULL)) {
		zend_throw_error(NULL, "The table is already constructed");
		RETURN_THROWS();
	}

	if (UNEXPECTED(size < 1 || size > TABLE_MAX_SIZE)) {
		zend_argument_value_error(1, "must be between 1 and %u", TABLE_MAX_SIZE);
		RETURN_THROWS();
	}

	uint64_t seed[2];

	if (UNEXPECTED(php_random_bytes_throw(seed, sizeof(seed)) == FAILURE)) {
		RETURN_THROWS();
	}

	uint32_t buckets = TABLE_MIN_BUCKETS;
	while (buckets < (uint32_t) size) {
		buckets <<= 1;
	}

	shared_table_t *table = pecalloc(1, sizeof(shared_table_t), 1);
	ZEND_ATOMIC_INT_INIT(&table->refcount, 1);
	ZEND_ATOMIC_INT_INIT(&table->used_rows, 0);
	ZEND_ATOMIC_INT_INIT(&table->pool_version, 0);
	ZEND_ATOMIC_INT_INIT(&table->sweep_start, 0);
	ZEND_ATOMIC_INT_INIT(&table->evict_next, 0);
	memcpy(table->seed, seed, sizeof(seed));
	table->bucket_count = buckets;
	table->row_count = buckets * 2;
	table->max_rows = (uint32_t) size;
	object->table = table;
}

METHOD(column)
{
	zend_string *name;
	zend_long type, size = 0;

	ZEND_PARSE_PARAMETERS_START(2, 3)
		Z_PARAM_STR(name)
		Z_PARAM_LONG(type)
		Z_PARAM_OPTIONAL
		Z_PARAM_LONG(size)
	ZEND_PARSE_PARAMETERS_END();

	shared_table_t *table = TABLE_FROM_OBJ(Z_OBJ_P(ZEND_THIS))->table;

	if (UNEXPECTED(table == NULL || table->memory != NULL)) {
		zend_throw_error(NULL, "A column can only be declared between the constructor and create()");
		RETURN_THROWS();
	}

	zend_ulong number;

	/* An array would turn such a name into an integer key */
	if (UNEXPECTED(ZSTR_LEN(name) == 0 || ZEND_HANDLE_NUMERIC_STR(ZSTR_VAL(name), ZSTR_LEN(name), number))) {
		zend_argument_value_error(1, "must be a non-empty string that is not an integer");
		RETURN_THROWS();
	}

	if (UNEXPECTED(table_find_column(table, name) != NULL)) {
		zend_argument_value_error(1, "names a column that already exists");
		RETURN_THROWS();
	}

	if (UNEXPECTED(type < TABLE_TYPE_INT || type > TABLE_TYPE_STRING)) {
		zend_argument_value_error(2, "must be one of the Async\\SharedTable::TYPE_* constants");
		RETURN_THROWS();
	}

	if (UNEXPECTED(type == TABLE_TYPE_STRING && (size < 1 || size > TABLE_MAX_SIZE))) {
		zend_argument_value_error(3, "must be between 1 and %u for a string column", TABLE_MAX_SIZE);
		RETURN_THROWS();
	}

	const size_t bytes = type == TABLE_TYPE_STRING ? sizeof(uint32_t) + (size_t) size : sizeof(double);
	const size_t data_size = table->data_size + ZEND_MM_ALIGNED_SIZE_EX(bytes, 8);

	if (UNEXPECTED(data_size > TABLE_MAX_SIZE)) {
		zend_value_error("A row can hold up to %u bytes", TABLE_MAX_SIZE);
		RETURN_THROWS();
	}

	table->columns = safe_perealloc(table->columns, table->column_count + 1, sizeof(table_column_t), 0, 1);
	table_column_t *column = &table->columns[table->column_count++];
	column->name = zend_string_init(ZSTR_VAL(name), ZSTR_LEN(name), true);
	/* Only the last holder of the table releases it, whichever thread that is */
	GC_MAKE_PERSISTENT_LOCAL(column->name);
	/* Threads must not write the cached hash one after another */
	zend_string_hash_val(column->name);
	column->type = (uint32_t) type;
	column->offset = (uint32_t) table->data_size;
	column->capacity = type == TABLE_TYPE_STRING ? (uint32_t) size : 0;
	table->data_size = data_size;

	RETURN_TRUE;
}

METHOD(create)
{
	bool evicts = false;

	ZEND_PARSE_PARAMETERS_START(0, 1)
		Z_PARAM_OPTIONAL
		Z_PARAM_BOOL(evicts)
	ZEND_PARSE_PARAMETERS_END();

	shared_table_t *table = TABLE_FROM_OBJ(Z_OBJ_P(ZEND_THIS))->table;

	if (UNEXPECTED(table == NULL || table->memory != NULL)) {
		zend_throw_error(NULL, "The table is already created");
		RETURN_THROWS();
	}

	if (UNEXPECTED(table->column_count == 0)) {
		zend_throw_error(NULL, "The table has no columns");
		RETURN_THROWS();
	}

	/* No two rows share a cache line, so writers of neighbours do not slow each other down */
	const size_t row_size = ZEND_MM_ALIGNED_SIZE_EX(offsetof(table_row_t, data) + table->data_size, TABLE_CACHE_LINE);
	const uint32_t slice_count = (table->bucket_count + TABLE_SLICE_BUCKETS - 1) / TABLE_SLICE_BUCKETS;
	bool overflow;
	const size_t memory_size = zend_safe_address(
		table->row_count, row_size, slice_count * sizeof(table_slice_t) + TABLE_CACHE_LINE, &overflow);
	/* Not pecalloc(), which ends the process when there is no memory */
	char *memory = overflow ? NULL : calloc(1, memory_size);

	if (UNEXPECTED(memory == NULL)) {
		zend_throw_error(NULL, "Not enough memory for a table of %" PRIu32 " rows of %zu bytes", table->row_count, row_size);
		RETURN_THROWS();
	}

	table->row_size = row_size;
	table->memory_size = memory_size;
	table->rows = (char *) ZEND_MM_ALIGNED_SIZE_EX((uintptr_t) memory, TABLE_CACHE_LINE);
	table->slices = (table_slice_t *) (table->rows + table->row_count * row_size);
	table->slice_count = slice_count;

	for (uint32_t i = 0; i < slice_count; i++) {
		ZEND_ATOMIC_INT64_INIT(&table->slices[i].earliest, TABLE_NEVER);
		ZEND_ATOMIC_INT64_INIT(&table->slices[i].written, TABLE_NEVER);
		ZEND_ATOMIC_INT_INIT(&table->slices[i].version, 0);
	}

	table->evicts = evicts;
	table->pool_unused = table->bucket_count;
	table->memory = memory;

	RETURN_TRUE;
}

static void table_write_method(INTERNAL_FUNCTION_PARAMETERS, table_write_mode_t mode)
{
	zend_string *key;
	HashTable *array;
	double ttl = 0;
	bool keep_ttl = mode == TABLE_UPDATE;

	ZEND_PARSE_PARAMETERS_START(2, 3)
		Z_PARAM_STR(key)
		Z_PARAM_ARRAY_HT(array)
		Z_PARAM_OPTIONAL
		Z_PARAM_DOUBLE_EX(ttl, keep_ttl, mode == TABLE_UPDATE, 0)
	ZEND_PARSE_PARAMETERS_END();

	THIS_CREATED_TABLE(object, table);
	(void) object;
	uint64_t expires;

	if (UNEXPECTED(!table_check_key(key) || !table_expiry(ttl, 3, &expires))) {
		RETURN_THROWS();
	}

	table_values_t *values = table_values_new(table, array);

	if (UNEXPECTED(values == NULL)) {
		RETURN_THROWS();
	}

	RETVAL_BOOL(table_write(table, key, values, NULL, mode, keep_ttl ? TABLE_KEEP_EXPIRY : expires));
	table_values_free(values);
}

METHOD(set)
{
	table_write_method(INTERNAL_FUNCTION_PARAM_PASSTHRU, TABLE_SET);
}

METHOD(add)
{
	table_write_method(INTERNAL_FUNCTION_PARAM_PASSTHRU, TABLE_ADD);
}

METHOD(update)
{
	table_write_method(INTERNAL_FUNCTION_PARAM_PASSTHRU, TABLE_UPDATE);
}

/* NULL with an exception */
static table_values_t *table_expected_new(const shared_table_t *table, HashTable *array)
{
	if (UNEXPECTED(zend_hash_num_elements(array) == 0)) {
		zend_argument_value_error(2, "must not be empty");
		return NULL;
	}

	return table_values_new(table, array);
}

METHOD(cmpset)
{
	zend_string *key;
	HashTable *expected_array, *array;
	double ttl = 0;
	bool keep_ttl = true;

	ZEND_PARSE_PARAMETERS_START(3, 4)
		Z_PARAM_STR(key)
		Z_PARAM_ARRAY_HT(expected_array)
		Z_PARAM_ARRAY_HT(array)
		Z_PARAM_OPTIONAL
		Z_PARAM_DOUBLE_OR_NULL(ttl, keep_ttl)
	ZEND_PARSE_PARAMETERS_END();

	THIS_CREATED_TABLE(object, table);
	(void) object;
	uint64_t expires;

	if (UNEXPECTED(!table_check_key(key) || !table_expiry(ttl, 4, &expires))) {
		RETURN_THROWS();
	}

	table_values_t *expected = table_expected_new(table, expected_array);

	if (UNEXPECTED(expected == NULL)) {
		RETURN_THROWS();
	}

	table_values_t *values = table_values_new(table, array);

	if (EXPECTED(values != NULL)) {
		RETVAL_BOOL(table_write(
			table, key, values, expected, TABLE_UPDATE, keep_ttl ? TABLE_KEEP_EXPIRY : expires));
		table_values_free(values);
	}

	table_values_free(expected);
}

static void table_get_method(INTERNAL_FUNCTION_PARAMETERS, bool and_delete)
{
	zend_string *key, *name = NULL;

	ZEND_PARSE_PARAMETERS_START(1, 2)
		Z_PARAM_STR(key)
		Z_PARAM_OPTIONAL
		Z_PARAM_STR_OR_NULL(name)
	ZEND_PARSE_PARAMETERS_END();

	THIS_CREATED_TABLE(object, table);
	const table_column_t *column = NULL;

	if (UNEXPECTED(!table_check_key(key) || (name != NULL && (column = table_require_column(table, name)) == NULL))) {
		RETURN_THROWS();
	}

	const size_t size = table_copy_size(table, column);
	uint64_t on_stack[TABLE_COPY_ON_STACK / sizeof(uint64_t)];
	char *copy = size <= sizeof(on_stack) ? (char *) on_stack : emalloc(size);
	const bool found = and_delete
		? table_delete(table, key, NULL, column, copy)
		: table_read(table, key, column, copy, NULL);

	if (!found) {
		RETVAL_FALSE;
	} else if (column != NULL) {
		table_value_to_zval(column, copy, return_value);
	} else {
		table_data_to_array(object, copy, return_value);
	}

	if (copy != (char *) on_stack) {
		efree(copy);
	}
}

METHOD(get)
{
	table_get_method(INTERNAL_FUNCTION_PARAM_PASSTHRU, false);
}

METHOD(getdel)
{
	table_get_method(INTERNAL_FUNCTION_PARAM_PASSTHRU, true);
}

METHOD(del)
{
	zend_string *key;

	ZEND_PARSE_PARAMETERS_START(1, 1)
		Z_PARAM_STR(key)
	ZEND_PARSE_PARAMETERS_END();

	THIS_CREATED_TABLE(object, table);
	(void) object;

	if (UNEXPECTED(!table_check_key(key))) {
		RETURN_THROWS();
	}

	RETURN_BOOL(table_delete(table, key, NULL, NULL, NULL));
}

METHOD(cmpdel)
{
	zend_string *key;
	HashTable *expected_array;

	ZEND_PARSE_PARAMETERS_START(2, 2)
		Z_PARAM_STR(key)
		Z_PARAM_ARRAY_HT(expected_array)
	ZEND_PARSE_PARAMETERS_END();

	THIS_CREATED_TABLE(object, table);
	(void) object;
	table_values_t *expected;

	if (UNEXPECTED(!table_check_key(key) || (expected = table_expected_new(table, expected_array)) == NULL)) {
		RETURN_THROWS();
	}

	RETVAL_BOOL(table_delete(table, key, expected, NULL, NULL));
	table_values_free(expected);
}

METHOD(exists)
{
	zend_string *key;

	ZEND_PARSE_PARAMETERS_START(1, 1)
		Z_PARAM_STR(key)
	ZEND_PARSE_PARAMETERS_END();

	THIS_CREATED_TABLE(object, table);
	(void) object;

	if (UNEXPECTED(!table_check_key(key))) {
		RETURN_THROWS();
	}

	RETURN_BOOL(table_read(table, key, NULL, NULL, NULL));
}

static void table_incr_method(INTERNAL_FUNCTION_PARAMETERS, bool negate)
{
	zend_string *key, *name;
	zval *by = NULL;
	double ttl = 0;

	ZEND_PARSE_PARAMETERS_START(2, 4)
		Z_PARAM_STR(key)
		Z_PARAM_STR(name)
		Z_PARAM_OPTIONAL
		Z_PARAM_NUMBER(by)
		Z_PARAM_DOUBLE(ttl)
	ZEND_PARSE_PARAMETERS_END();

	THIS_CREATED_TABLE(object, table);
	(void) object;
	const table_column_t *column;
	uint64_t expires;

	if (UNEXPECTED(!table_check_key(key) || (column = table_require_column(table, name)) == NULL
			|| !table_expiry(ttl, 4, &expires))) {
		RETURN_THROWS();
	}

	if (UNEXPECTED(column->type == TABLE_TYPE_STRING)) {
		zend_argument_value_error(2, "must name a column of numbers");
		RETURN_THROWS();
	}

	const bool is_float = column->type == TABLE_TYPE_FLOAT;

	if (UNEXPECTED(!is_float && by != NULL && Z_TYPE_P(by) == IS_DOUBLE)) {
		zend_argument_type_error(3, "must be of type int for an integer column, float given");
		RETURN_THROWS();
	}

	/* A large float has no int form, and asking for it would warn */
	zend_long lval = by != NULL && !is_float ? Z_LVAL_P(by) : 1;
	double dval = by != NULL ? zval_get_double(by) : 1.0;

	if (negate) {
		lval = (zend_long) (0 - (zend_ulong) lval);
		dval = -dval;
	}

	const uint32_t hash = table_hash(table, key);
	table_row_t *bucket = table_bucket(table, hash);
	table_row_t *row;

	while (true) {
		table_row_t *vacant = NULL, *last = NULL;

		table_lock(&bucket->version);
		row = table_find(table, bucket, key, hash, &vacant, &last);

		if (row != NULL) {
			table_mark_recent(table, row);
		} else if ((row = table_insert(table, key, hash, vacant, last)) != NULL) {
			table_set_expiry(table, bucket, row, expires);
		}

		if (EXPECTED(row != NULL)) {
			char *data = row->data + column->offset;

			if (is_float) {
				double number;
				memcpy(&number, data, sizeof(number));
				dval += number;
				memcpy(data, &dval, sizeof(dval));
			} else {
				/* Past the largest number it goes on from the smallest */
				zend_ulong number;
				memcpy(&number, data, sizeof(number));
				number += (zend_ulong) lval;
				lval = (zend_long) number;
				memcpy(data, &number, sizeof(number));
			}
		}

		table_unlock(&bucket->version);

		if (EXPECTED(row != NULL) || !table_make_room(table)) {
			break;
		}
	}

	if (UNEXPECTED(row == NULL)) {
		RETURN_FALSE;
	}

	if (is_float) {
		RETURN_DOUBLE(dval);
	}

	RETURN_LONG(lval);
}

METHOD(incr)
{
	table_incr_method(INTERNAL_FUNCTION_PARAM_PASSTHRU, false);
}

METHOD(decr)
{
	table_incr_method(INTERNAL_FUNCTION_PARAM_PASSTHRU, true);
}

METHOD(expire)
{
	zend_string *key;
	double ttl;

	ZEND_PARSE_PARAMETERS_START(2, 2)
		Z_PARAM_STR(key)
		Z_PARAM_DOUBLE(ttl)
	ZEND_PARSE_PARAMETERS_END();

	THIS_CREATED_TABLE(object, table);
	(void) object;
	uint64_t expires;

	if (UNEXPECTED(!table_check_key(key) || !table_expiry(ttl, 2, &expires))) {
		RETURN_THROWS();
	}

	const uint32_t hash = table_hash(table, key);
	table_row_t *bucket = table_bucket(table, hash);

	table_lock(&bucket->version);
	table_row_t *row = table_find(table, bucket, key, hash, NULL, NULL);
	if (row != NULL) {
		table_mark_recent(table, row);
		table_set_expiry(table, bucket, row, expires);
	}
	table_unlock(&bucket->version);

	RETURN_BOOL(row != NULL);
}

METHOD(ttl)
{
	zend_string *key;

	ZEND_PARSE_PARAMETERS_START(1, 1)
		Z_PARAM_STR(key)
	ZEND_PARSE_PARAMETERS_END();

	THIS_CREATED_TABLE(object, table);
	(void) object;
	uint64_t expires;

	if (UNEXPECTED(!table_check_key(key))) {
		RETURN_THROWS();
	}

	if (!table_read(table, key, NULL, NULL, &expires)) {
		RETURN_FALSE;
	}

	if (expires == 0) {
		RETURN_NULL();
	}

	const uint64_t now = zend_hrtime();
	RETURN_DOUBLE(expires > now ? (double) (expires - now) / ZEND_NANO_IN_SEC : 0.0);
}

METHOD(purge)
{
	ZEND_PARSE_PARAMETERS_NONE();
	THIS_CREATED_TABLE(object, table);
	(void) object;

	zend_long removed = 0;

	for (uint32_t i = 0; i < table->slice_count; i++) {
		removed += table_sweep(table, i, false);
	}

	RETURN_LONG(removed);
}

METHOD(clear)
{
	ZEND_PARSE_PARAMETERS_NONE();
	THIS_CREATED_TABLE(object, table);
	(void) object;

	for (uint32_t i = 0; i < table->slice_count; i++) {
		table_sweep(table, i, true);
	}
}

METHOD(count)
{
	ZEND_PARSE_PARAMETERS_NONE();
	THIS_CREATED_TABLE(object, table);
	(void) object;

	RETURN_LONG(zend_atomic_int_load_ex(&table->used_rows));
}

METHOD(getSize)
{
	ZEND_PARSE_PARAMETERS_NONE();
	THIS_CREATED_TABLE(object, table);
	(void) object;

	RETURN_LONG(table->max_rows);
}

METHOD(getMemorySize)
{
	ZEND_PARSE_PARAMETERS_NONE();
	THIS_CREATED_TABLE(object, table);
	(void) object;

	RETURN_LONG((zend_long) table->memory_size);
}

///////////////////////////////////////////////////////////////////////////////
// foreach
///////////////////////////////////////////////////////////////////////////////

/* Moves to the next live row in the order of the memory. A row never moves, so each one that
 * is there from the first step to the last is met exactly once. */
static void table_cursor_advance(table_cursor_t *cursor, table_object_t *object)
{
	const shared_table_t *table = object->table;
	char *copy = NULL;
	char key[TABLE_KEY_MAX];

	table_cursor_reset(cursor);

	/* The rows of the pool from pool_unused on were never taken. It only grows. */
	while (cursor->position < table->pool_unused) {
		const table_row_t *row = table_row(table, cursor->position++);

		if (!row->used) {
			continue;
		}

		if (copy == NULL) {
			copy = emalloc(table->data_size);
		}

		/* The hash names the bucket. The row may leave it before the lock is taken. */
		const uint32_t hash = row->hash;
		table_row_t *bucket = table_bucket(table, hash);

		table_lock(&bucket->version);
		const table_row_t *member = bucket;
		while (member != row && member->next != 0) {
			member = table_row(table, member->next);
		}
		const bool alive = member == row && table_is_alive(row);
		const size_t key_len = row->key_len;
		if (alive) {
			memcpy(key, row->key, key_len);
			table_copy_row(table, NULL, copy, row);
		}
		table_unlock(&bucket->version);

		if (alive) {
			cursor->key = zend_string_init(key, key_len, false);
			table_data_to_array(object, copy, &cursor->row);
			break;
		}
	}

	if (copy != NULL) {
		efree(copy);
	}
}

METHOD(rewind)
{
	ZEND_PARSE_PARAMETERS_NONE();
	THIS_CREATED_TABLE(object, table);
	(void) table;

	object->cursor.position = 0;
	table_cursor_advance(&object->cursor, object);
}

METHOD(next)
{
	ZEND_PARSE_PARAMETERS_NONE();
	THIS_CREATED_TABLE(object, table);
	(void) table;

	table_cursor_advance(&object->cursor, object);
}

METHOD(valid)
{
	ZEND_PARSE_PARAMETERS_NONE();

	RETURN_BOOL(TABLE_FROM_OBJ(Z_OBJ_P(ZEND_THIS))->cursor.key != NULL);
}

METHOD(current)
{
	ZEND_PARSE_PARAMETERS_NONE();

	const table_object_t *object = TABLE_FROM_OBJ(Z_OBJ_P(ZEND_THIS));

	if (UNEXPECTED(object->cursor.key == NULL)) {
		zend_throw_error(NULL, "There is no current row");
		RETURN_THROWS();
	}

	RETURN_COPY(&object->cursor.row);
}

METHOD(key)
{
	ZEND_PARSE_PARAMETERS_NONE();

	const table_object_t *object = TABLE_FROM_OBJ(Z_OBJ_P(ZEND_THIS));

	if (UNEXPECTED(object->cursor.key == NULL)) {
		zend_throw_error(NULL, "There is no current row");
		RETURN_THROWS();
	}

	RETURN_STR_COPY(object->cursor.key);
}

static void table_iterator_dtor(zend_object_iterator *base)
{
	table_cursor_reset(&((table_iterator_t *) base)->cursor);
	zval_ptr_dtor(&base->data);
}

static zend_result table_iterator_valid(zend_object_iterator *base)
{
	return ((table_iterator_t *) base)->cursor.key != NULL ? SUCCESS : FAILURE;
}

static zval *table_iterator_current(zend_object_iterator *base)
{
	return &((table_iterator_t *) base)->cursor.row;
}

static void table_iterator_key(zend_object_iterator *base, zval *key)
{
	ZVAL_STR_COPY(key, ((table_iterator_t *) base)->cursor.key);
}

static void table_iterator_next(zend_object_iterator *base)
{
	table_cursor_advance(&((table_iterator_t *) base)->cursor, TABLE_FROM_OBJ(Z_OBJ(base->data)));
}

static void table_iterator_rewind(zend_object_iterator *base)
{
	((table_iterator_t *) base)->cursor.position = 0;
	table_iterator_next(base);
}

static const zend_object_iterator_funcs table_iterator_funcs = {
	.dtor = table_iterator_dtor,
	.valid = table_iterator_valid,
	.get_current_data = table_iterator_current,
	.get_current_key = table_iterator_key,
	.move_forward = table_iterator_next,
	.rewind = table_iterator_rewind,
};

/* Coroutines share the object, so the cursor of a foreach cannot live in it: two loops would
 * divide the rows between them. */
static zend_object_iterator *table_get_iterator(zend_class_entry *ce, zval *object, int by_ref)
{
	const shared_table_t *table = TABLE_FROM_OBJ(Z_OBJ_P(object))->table;

	if (UNEXPECTED(by_ref)) {
		zend_throw_error(NULL, "An iterator cannot be used with foreach by reference");
		return NULL;
	}

	if (UNEXPECTED(table == NULL || table->memory == NULL)) {
		zend_throw_error(NULL, "The table is not created: call create() first");
		return NULL;
	}

	table_iterator_t *iterator = ecalloc(1, sizeof(table_iterator_t));
	zend_iterator_init(&iterator->base);
	ZVAL_OBJ_COPY(&iterator->base.data, Z_OBJ_P(object));
	iterator->base.funcs = &table_iterator_funcs;

	return &iterator->base;
}

///////////////////////////////////////////////////////////////////////////////

void async_register_shared_table_ce(void)
{
	async_ce_shared_table = register_class_Async_SharedTable(zend_ce_iterator, zend_ce_countable);
	async_ce_shared_table->create_object = table_create_object;
	async_ce_shared_table->default_object_handlers = &table_handlers;
	async_ce_shared_table->get_iterator = table_get_iterator;

	memcpy(&table_handlers, &std_object_handlers, sizeof(zend_object_handlers));
	table_handlers.offset = offsetof(table_object_t, std);
	table_handlers.free_obj = table_free_object;
	table_handlers.clone_obj = NULL;
	table_handlers.transfer_obj = table_transfer_object;
}
