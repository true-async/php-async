--TEST--
SharedTable: misuse throws and changes nothing
--FILE--
<?php

use Async\SharedTable;

function attempt(string $what, callable $code): void
{
    try {
        $code();
        echo "$what: no error\n";
    } catch (\Throwable $e) {
        echo "$what: ", $e::class, ': ', $e->getMessage(), "\n";
    }
}

attempt('size', fn () => new SharedTable(0));
$table = new SharedTable(2);
attempt('no columns', fn () => $table->create());
attempt('before create', fn () => $table->get('a'));
attempt('name', fn () => $table->column('12', SharedTable::TYPE_INT));
attempt('type', fn () => $table->column('x', 9));
attempt('string size', fn () => $table->column('x', SharedTable::TYPE_STRING));
$table->column('n', SharedTable::TYPE_INT);
attempt('twice', fn () => $table->column('n', SharedTable::TYPE_INT));
$table->column('s', SharedTable::TYPE_STRING, 4);
$table->create();
attempt('column after create', fn () => $table->column('z', SharedTable::TYPE_INT));
attempt('create twice', fn () => $table->create());
attempt('empty key', fn () => $table->get(''));
attempt('long key', fn () => $table->set(str_repeat('k', 64), ['n' => 1]));
var_dump($table->set(str_repeat('k', 63), ['n' => 1]));
attempt('unknown column', fn () => $table->set('a', ['n' => 1, 'nope' => 1]));
attempt('list', fn () => $table->set('a', [1]));
attempt('read unknown', fn () => $table->get('a', 'nope'));
attempt('long string', fn () => $table->set('a', ['n' => 1, 's' => '12345']));
attempt('conversion', fn () => $table->set('a', ['s' => new class { function __toString(): string { throw new LogicException('from __toString'); } }]));
var_dump($table->exists('a'));
attempt('expected', fn () => $table->cmpset('a', [], ['n' => 1]));
attempt('incr string', fn () => $table->incr('a', 's'));
attempt('incr float', fn () => $table->incr('a', 'n', 1.5));
attempt('ttl', fn () => $table->set('a', ['n' => 1], -1));
attempt('ttl nan', fn () => $table->expire('a', NAN));
attempt('clone', fn () => clone $table);
attempt('serialize', fn () => serialize($table));
attempt('constructor', fn () => $table->__construct(5));
attempt('current', fn () => $table->current());
?>
--EXPECT--
size: ValueError: Async\SharedTable::__construct(): Argument #1 ($size) must be between 1 and 1073741824
no columns: Error: The table has no columns
before create: Error: The table is not created: call create() first
name: ValueError: Async\SharedTable::column(): Argument #1 ($name) must be a non-empty string that is not an integer
type: ValueError: Async\SharedTable::column(): Argument #2 ($type) must be one of the Async\SharedTable::TYPE_* constants
string size: ValueError: Async\SharedTable::column(): Argument #3 ($size) must be between 1 and 1073741824 for a string column
twice: ValueError: Async\SharedTable::column(): Argument #1 ($name) names a column that already exists
column after create: Error: A column can only be declared between the constructor and create()
create twice: Error: The table is already created
empty key: ValueError: Async\SharedTable::get(): Argument #1 ($key) must be between 1 and 63 bytes long
long key: ValueError: Async\SharedTable::set(): Argument #1 ($key) must be between 1 and 63 bytes long
bool(true)
unknown column: ValueError: Column "nope" does not exist
list: ValueError: Column "" does not exist
read unknown: ValueError: Column "nope" does not exist
long string: ValueError: Column "s" holds up to 4 bytes, 5 given
conversion: LogicException: from __toString
bool(false)
expected: ValueError: Async\SharedTable::cmpset(): Argument #2 ($expected) must not be empty
incr string: ValueError: Async\SharedTable::incr(): Argument #2 ($column) must name a column of numbers
incr float: TypeError: Async\SharedTable::incr(): Argument #3 ($by) must be of type int for an integer column, float given
ttl: ValueError: Async\SharedTable::set(): Argument #3 ($ttl) must be greater than or equal to 0
ttl nan: ValueError: Async\SharedTable::expire(): Argument #2 ($ttl) must be greater than or equal to 0
clone: Error: Trying to clone an uncloneable object of class Async\SharedTable
serialize: Exception: Serialization of 'Async\SharedTable' is not allowed
constructor: Error: The table is already constructed
current: Error: There is no current row
