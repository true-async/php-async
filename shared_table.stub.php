<?php

/** @generate-class-entries */

namespace Async;

/**
 * A table in memory shared by every thread of the process.
 *
 * Rows have a fixed size: the columns are declared first, create() allocates the whole table,
 * and strings are stored inside the row. A table is passed to another thread like any value,
 * captured by the closure it runs or sent through a ThreadChannel, and each thread reads and
 * writes the same memory.
 *
 * Every operation on one row is atomic; there is none over several rows. No operation suspends
 * the coroutine.
 *
 * @strict-properties
 * @not-serializable
 */
final class SharedTable implements \Iterator, \Countable
{
    /** @var int */
    public const TYPE_INT = 1;

    /** @var int */
    public const TYPE_FLOAT = 2;

    /** @var int */
    public const TYPE_STRING = 3;

    /**
     * @param int $size Rows the table can hold
     */
    public function __construct(int $size) {}

    /**
     * Declare a column. Only before create().
     *
     * @param int $size Bytes a string column holds; ignored for the other types
     * @return bool Always true: a failure throws
     */
    public function column(string $name, int $type, int $size = 0): bool {}

    /**
     * Allocate the table. The system gives it real memory page by page, as rows are first written.
     *
     * With $evict an insert into a full table never fails: it deletes an expired row, or else
     * another one. Rows used lately usually stay, and a new row counts as used from the first
     * time it is read or written again; still any row may vanish, so what must not, such as a
     * lock, belongs in a table without it. foreach and cmpset() do not count as use.
     *
     * @return bool Always true: a failure throws
     */
    public function create(bool $evict = false): bool {}

    /**
     * Write a row. Columns left out keep their value, or are 0, 0.0 and '' in a new row.
     * Each value is converted to the type of its column as by a cast.
     *
     * @param string $key 1 to 63 bytes
     * @param float $ttl Seconds the row lives; 0 for no limit, which also lifts an earlier one
     * @return bool false when the key is new and the table is full and does not evict
     * @throws \ValueError when a column does not exist or a string does not fit its column
     */
    public function set(string $key, array $values, float $ttl = 0): bool {}

    /**
     * Write a row only if the key is not there.
     *
     * @return bool false when the key exists or the table is full and does not evict
     */
    public function add(string $key, array $values, float $ttl = 0): bool {}

    /**
     * Write columns of an existing row.
     *
     * @param float|null $ttl Null keeps the time to live, 0 lifts it
     */
    public function update(string $key, array $values, ?float $ttl = null): bool {}

    /**
     * Write columns of a row only if the expected ones still hold the given values.
     *
     * In a table that evicts this does not count as use of the row, nor does renewing its time so;
     * exists() does.
     *
     * @param float|null $ttl Null keeps the time to live, 0 lifts it
     */
    public function cmpset(string $key, array $expected, array $values, ?float $ttl = null): bool {}

    /**
     * The row as an array, or the value of one column. False when the key is not there.
     */
    public function get(string $key, ?string $column = null): array|int|float|string|false {}

    /**
     * Read a row, or one of its columns, and delete the row in the same step.
     */
    public function getdel(string $key, ?string $column = null): array|int|float|string|false {}

    public function del(string $key): bool {}

    /**
     * Delete a row only if the expected columns still hold the given values.
     */
    public function cmpdel(string $key, array $expected): bool {}

    public function exists(string $key): bool {}

    /**
     * Add to a number and return the result. A missing row is created. The time to live of an
     * existing row does not change.
     *
     * @param float $ttl Time to live of the row when it is created here; 0 for no limit
     * @return int|float|false false when the key is new and the table is full and does not evict
     */
    public function incr(string $key, string $column, int|float $by = 1, float $ttl = 0): int|float|false {}

    public function decr(string $key, string $column, int|float $by = 1, float $ttl = 0): int|float|false {}

    /**
     * Set the time to live of a row, in seconds from now; 0 lifts it.
     */
    public function expire(string $key, float $ttl): bool {}

    /**
     * Seconds a row still has to live, null when it has no limit, false when it is not there.
     */
    public function ttl(string $key): float|null|false {}

    /**
     * Delete the rows whose time is over. An expired row is invisible without it and its place
     * is reused, but it takes a place and count() includes it until then.
     *
     * An insert into a full table does it by itself where it has to.
     *
     * @return int Rows deleted
     */
    public function purge(): int {}

    /**
     * Delete every row.
     */
    public function clear(): void {}

    /**
     * Rows in the table.
     */
    public function count(): int {}

    /**
     * Rows the table can hold.
     */
    public function getSize(): int {}

    /**
     * Bytes the table reserves. It takes real memory page by page, as rows are first written.
     */
    public function getMemorySize(): int {}

    public function rewind(): void {}

    public function valid(): bool {}

    public function current(): array {}

    public function key(): string {}

    public function next(): void {}
}
