/* This is a generated file, edit shared_table.stub.php instead.
 * Stub hash: 32a4daf855e85d338a4e43058d1c1ac401ed332b */

ZEND_BEGIN_ARG_INFO_EX(arginfo_class_Async_SharedTable___construct, 0, 0, 1)
	ZEND_ARG_TYPE_INFO(0, size, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_class_Async_SharedTable_column, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_TYPE_INFO(0, name, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO(0, type, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, size, IS_LONG, 0, "0")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_class_Async_SharedTable_create, 0, 0, _IS_BOOL, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, evict, _IS_BOOL, 0, "false")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_class_Async_SharedTable_set, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_TYPE_INFO(0, key, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO(0, values, IS_ARRAY, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, ttl, IS_DOUBLE, 0, "0")
ZEND_END_ARG_INFO()

#define arginfo_class_Async_SharedTable_add arginfo_class_Async_SharedTable_set

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_class_Async_SharedTable_update, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_TYPE_INFO(0, key, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO(0, values, IS_ARRAY, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, ttl, IS_DOUBLE, 1, "null")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_class_Async_SharedTable_cmpset, 0, 3, _IS_BOOL, 0)
	ZEND_ARG_TYPE_INFO(0, key, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO(0, expected, IS_ARRAY, 0)
	ZEND_ARG_TYPE_INFO(0, values, IS_ARRAY, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, ttl, IS_DOUBLE, 1, "null")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_class_Async_SharedTable_get, 0, 1, MAY_BE_ARRAY|MAY_BE_LONG|MAY_BE_DOUBLE|MAY_BE_STRING|MAY_BE_FALSE)
	ZEND_ARG_TYPE_INFO(0, key, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, column, IS_STRING, 1, "null")
ZEND_END_ARG_INFO()

#define arginfo_class_Async_SharedTable_getdel arginfo_class_Async_SharedTable_get

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_class_Async_SharedTable_del, 0, 1, _IS_BOOL, 0)
	ZEND_ARG_TYPE_INFO(0, key, IS_STRING, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_class_Async_SharedTable_cmpdel, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_TYPE_INFO(0, key, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO(0, expected, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

#define arginfo_class_Async_SharedTable_exists arginfo_class_Async_SharedTable_del

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_class_Async_SharedTable_incr, 0, 2, MAY_BE_LONG|MAY_BE_DOUBLE|MAY_BE_FALSE)
	ZEND_ARG_TYPE_INFO(0, key, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO(0, column, IS_STRING, 0)
	ZEND_ARG_TYPE_MASK(0, by, MAY_BE_LONG|MAY_BE_DOUBLE, "1")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, ttl, IS_DOUBLE, 0, "0")
ZEND_END_ARG_INFO()

#define arginfo_class_Async_SharedTable_decr arginfo_class_Async_SharedTable_incr

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_class_Async_SharedTable_expire, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_TYPE_INFO(0, key, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO(0, ttl, IS_DOUBLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_class_Async_SharedTable_ttl, 0, 1, MAY_BE_DOUBLE|MAY_BE_NULL|MAY_BE_FALSE)
	ZEND_ARG_TYPE_INFO(0, key, IS_STRING, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_class_Async_SharedTable_purge, 0, 0, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_class_Async_SharedTable_clear, 0, 0, IS_VOID, 0)
ZEND_END_ARG_INFO()

#define arginfo_class_Async_SharedTable_count arginfo_class_Async_SharedTable_purge

#define arginfo_class_Async_SharedTable_getSize arginfo_class_Async_SharedTable_purge

#define arginfo_class_Async_SharedTable_getMemorySize arginfo_class_Async_SharedTable_purge

#define arginfo_class_Async_SharedTable_rewind arginfo_class_Async_SharedTable_clear

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_class_Async_SharedTable_valid, 0, 0, _IS_BOOL, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_class_Async_SharedTable_current, 0, 0, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_class_Async_SharedTable_key, 0, 0, IS_STRING, 0)
ZEND_END_ARG_INFO()

#define arginfo_class_Async_SharedTable_next arginfo_class_Async_SharedTable_clear

ZEND_METHOD(Async_SharedTable, __construct);
ZEND_METHOD(Async_SharedTable, column);
ZEND_METHOD(Async_SharedTable, create);
ZEND_METHOD(Async_SharedTable, set);
ZEND_METHOD(Async_SharedTable, add);
ZEND_METHOD(Async_SharedTable, update);
ZEND_METHOD(Async_SharedTable, cmpset);
ZEND_METHOD(Async_SharedTable, get);
ZEND_METHOD(Async_SharedTable, getdel);
ZEND_METHOD(Async_SharedTable, del);
ZEND_METHOD(Async_SharedTable, cmpdel);
ZEND_METHOD(Async_SharedTable, exists);
ZEND_METHOD(Async_SharedTable, incr);
ZEND_METHOD(Async_SharedTable, decr);
ZEND_METHOD(Async_SharedTable, expire);
ZEND_METHOD(Async_SharedTable, ttl);
ZEND_METHOD(Async_SharedTable, purge);
ZEND_METHOD(Async_SharedTable, clear);
ZEND_METHOD(Async_SharedTable, count);
ZEND_METHOD(Async_SharedTable, getSize);
ZEND_METHOD(Async_SharedTable, getMemorySize);
ZEND_METHOD(Async_SharedTable, rewind);
ZEND_METHOD(Async_SharedTable, valid);
ZEND_METHOD(Async_SharedTable, current);
ZEND_METHOD(Async_SharedTable, key);
ZEND_METHOD(Async_SharedTable, next);

static const zend_function_entry class_Async_SharedTable_methods[] = {
	ZEND_ME(Async_SharedTable, __construct, arginfo_class_Async_SharedTable___construct, ZEND_ACC_PUBLIC)
	ZEND_ME(Async_SharedTable, column, arginfo_class_Async_SharedTable_column, ZEND_ACC_PUBLIC)
	ZEND_ME(Async_SharedTable, create, arginfo_class_Async_SharedTable_create, ZEND_ACC_PUBLIC)
	ZEND_ME(Async_SharedTable, set, arginfo_class_Async_SharedTable_set, ZEND_ACC_PUBLIC)
	ZEND_ME(Async_SharedTable, add, arginfo_class_Async_SharedTable_add, ZEND_ACC_PUBLIC)
	ZEND_ME(Async_SharedTable, update, arginfo_class_Async_SharedTable_update, ZEND_ACC_PUBLIC)
	ZEND_ME(Async_SharedTable, cmpset, arginfo_class_Async_SharedTable_cmpset, ZEND_ACC_PUBLIC)
	ZEND_ME(Async_SharedTable, get, arginfo_class_Async_SharedTable_get, ZEND_ACC_PUBLIC)
	ZEND_ME(Async_SharedTable, getdel, arginfo_class_Async_SharedTable_getdel, ZEND_ACC_PUBLIC)
	ZEND_ME(Async_SharedTable, del, arginfo_class_Async_SharedTable_del, ZEND_ACC_PUBLIC)
	ZEND_ME(Async_SharedTable, cmpdel, arginfo_class_Async_SharedTable_cmpdel, ZEND_ACC_PUBLIC)
	ZEND_ME(Async_SharedTable, exists, arginfo_class_Async_SharedTable_exists, ZEND_ACC_PUBLIC)
	ZEND_ME(Async_SharedTable, incr, arginfo_class_Async_SharedTable_incr, ZEND_ACC_PUBLIC)
	ZEND_ME(Async_SharedTable, decr, arginfo_class_Async_SharedTable_decr, ZEND_ACC_PUBLIC)
	ZEND_ME(Async_SharedTable, expire, arginfo_class_Async_SharedTable_expire, ZEND_ACC_PUBLIC)
	ZEND_ME(Async_SharedTable, ttl, arginfo_class_Async_SharedTable_ttl, ZEND_ACC_PUBLIC)
	ZEND_ME(Async_SharedTable, purge, arginfo_class_Async_SharedTable_purge, ZEND_ACC_PUBLIC)
	ZEND_ME(Async_SharedTable, clear, arginfo_class_Async_SharedTable_clear, ZEND_ACC_PUBLIC)
	ZEND_ME(Async_SharedTable, count, arginfo_class_Async_SharedTable_count, ZEND_ACC_PUBLIC)
	ZEND_ME(Async_SharedTable, getSize, arginfo_class_Async_SharedTable_getSize, ZEND_ACC_PUBLIC)
	ZEND_ME(Async_SharedTable, getMemorySize, arginfo_class_Async_SharedTable_getMemorySize, ZEND_ACC_PUBLIC)
	ZEND_ME(Async_SharedTable, rewind, arginfo_class_Async_SharedTable_rewind, ZEND_ACC_PUBLIC)
	ZEND_ME(Async_SharedTable, valid, arginfo_class_Async_SharedTable_valid, ZEND_ACC_PUBLIC)
	ZEND_ME(Async_SharedTable, current, arginfo_class_Async_SharedTable_current, ZEND_ACC_PUBLIC)
	ZEND_ME(Async_SharedTable, key, arginfo_class_Async_SharedTable_key, ZEND_ACC_PUBLIC)
	ZEND_ME(Async_SharedTable, next, arginfo_class_Async_SharedTable_next, ZEND_ACC_PUBLIC)
	ZEND_FE_END
};

static zend_class_entry *register_class_Async_SharedTable(zend_class_entry *class_entry_Iterator, zend_class_entry *class_entry_Countable)
{
	zend_class_entry ce, *class_entry;

	INIT_NS_CLASS_ENTRY(ce, "Async", "SharedTable", class_Async_SharedTable_methods);
	class_entry = zend_register_internal_class_with_flags(&ce, NULL, ZEND_ACC_FINAL|ZEND_ACC_NO_DYNAMIC_PROPERTIES|ZEND_ACC_NOT_SERIALIZABLE);
	zend_class_implements(class_entry, 2, class_entry_Iterator, class_entry_Countable);

	zval const_TYPE_INT_value;
	ZVAL_LONG(&const_TYPE_INT_value, 1);
	zend_string *const_TYPE_INT_name = zend_string_init_interned("TYPE_INT", sizeof("TYPE_INT") - 1, true);
	zend_declare_class_constant_ex(class_entry, const_TYPE_INT_name, &const_TYPE_INT_value, ZEND_ACC_PUBLIC, NULL);
	zend_string_release_ex(const_TYPE_INT_name, true);

	zval const_TYPE_FLOAT_value;
	ZVAL_LONG(&const_TYPE_FLOAT_value, 2);
	zend_string *const_TYPE_FLOAT_name = zend_string_init_interned("TYPE_FLOAT", sizeof("TYPE_FLOAT") - 1, true);
	zend_declare_class_constant_ex(class_entry, const_TYPE_FLOAT_name, &const_TYPE_FLOAT_value, ZEND_ACC_PUBLIC, NULL);
	zend_string_release_ex(const_TYPE_FLOAT_name, true);

	zval const_TYPE_STRING_value;
	ZVAL_LONG(&const_TYPE_STRING_value, 3);
	zend_string *const_TYPE_STRING_name = zend_string_init_interned("TYPE_STRING", sizeof("TYPE_STRING") - 1, true);
	zend_declare_class_constant_ex(class_entry, const_TYPE_STRING_name, &const_TYPE_STRING_value, ZEND_ACC_PUBLIC, NULL);
	zend_string_release_ex(const_TYPE_STRING_name, true);

	return class_entry;
}
