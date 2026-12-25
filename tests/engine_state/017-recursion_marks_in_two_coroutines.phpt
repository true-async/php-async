--TEST--
json_encode(), var_dump(), print_r() and var_export() of shared values in several coroutines
--FILE--
<?php

use function Async\{await, spawn, suspend};

require __DIR__ . '/../autoload/wait_until_blocked.inc';

class Entity implements JsonSerializable
{
    public $self;

    public function jsonSerialize(): mixed
    {
        suspend();

        return ['id' => 1];
    }

    public function __debugInfo(): array
    {
        suspend();

        return ['id' => 2];
    }
}

class Hooked
{
    public string $name {
        get {
            suspend();

            return 'hooked';
        }
    }
}

function together(string $name, Closure $function, int $count = 3): void
{
    $alone = await(spawn($function));
    $coroutines = [];

    for ($i = 0; $i < $count; $i++) {
        $coroutines[] = spawn($function);
    }

    $same = array_filter(array_map(outcome(...), $coroutines), fn ($outcome) => $outcome === var_export($alone, true));
    echo $name, ': ', count($same), ' of ', $count, ' as ', json_encode($alone), "\n";
}

$entity = new Entity();
$list = new ArrayObject(['a' => [$entity, 'b' => [$entity]]])->getArrayCopy();
$holder = new stdClass();
$holder->list = $list;
$holder->entity = $entity;
$hooked = new Hooked();

together('json_encode(object)', fn () => json_encode($entity));
together('json_encode(array)', fn () => json_encode($list));
together('json_encode(holder)', fn () => json_encode($holder));
together('json_encode(hooked)', fn () => json_encode($hooked));
together('print_r', fn () => preg_replace('/\s+/', ' ', print_r($holder, true)));
together('var_export', fn () => preg_replace('/\s+/', '', var_export($hooked, true)));

function dumped(Closure $dump, mixed $value): string
{
    ob_start();
    $dump($value);

    return preg_replace('/\s+|refcount\(\d+\)/', '', ob_get_clean());
}

together('var_dump', fn () => dumped(var_dump(...), $holder));
together('debug_zval_dump', fn () => dumped(debug_zval_dump(...), $holder));

echo "a real recursion\n";
$loop = new stdClass();
$loop->entity = $entity;
$loop->loop = $loop;
together('json_encode', fn () => json_encode($loop, JSON_PARTIAL_OUTPUT_ON_ERROR) . json_last_error_msg());
together('print_r', fn () => preg_replace('/\s+/', ' ', print_r($loop, true)));

class Nested implements JsonSerializable
{
    public function jsonSerialize(): mixed
    {
        suspend();

        return json_encode($this) === false ? json_last_error_msg() : 'encoded';
    }
}

$nested = new Nested();
together('json_encode in jsonSerialize()', fn () => json_encode($nested));
?>
--EXPECT--
json_encode(object): 3 of 3 as "{\"id\":1}"
json_encode(array): 3 of 3 as "{\"a\":{\"0\":{\"id\":1},\"b\":[{\"id\":1}]}}"
json_encode(holder): 3 of 3 as "{\"list\":{\"a\":{\"0\":{\"id\":1},\"b\":[{\"id\":1}]}},\"entity\":{\"id\":1}}"
json_encode(hooked): 3 of 3 as "{\"name\":\"hooked\"}"
print_r: 3 of 3 as "stdClass Object ( [list] => Array ( [a] => Array ( [0] => Entity Object ( [id] => 2 ) [b] => Array ( [0] => Entity Object ( [id] => 2 ) ) ) ) [entity] => Entity Object ( [id] => 2 ) ) "
var_export: 3 of 3 as "\\Hooked::__set_state(array('name'=>'hooked',))"
var_dump: 3 of 3 as "object(stdClass)#2(2){[\"list\"]=>array(1){[\"a\"]=>array(2){[0]=>object(Entity)#1(1){[\"id\"]=>int(2)}[\"b\"]=>array(1){[0]=>object(Entity)#1(1){[\"id\"]=>int(2)}}}}[\"entity\"]=>object(Entity)#1(1){[\"id\"]=>int(2)}}"
debug_zval_dump: 3 of 3 as "object(stdClass)#2(2){[\"list\"]=>array(1){[\"a\"]=>array(2){[0]=>object(Entity)#1(1){[\"id\"]=>int(2)}[\"b\"]=>array(1)packed{[0]=>object(Entity)#1(1){[\"id\"]=>int(2)}}}}[\"entity\"]=>object(Entity)#1(1){[\"id\"]=>int(2)}}"
a real recursion
json_encode: 3 of 3 as "{\"entity\":{\"id\":1},\"loop\":null}Recursion detected"
print_r: 3 of 3 as "stdClass Object ( [entity] => Entity Object ( [id] => 2 ) [loop] => stdClass Object *RECURSION* ) "
json_encode in jsonSerialize(): 3 of 3 as "\"Recursion detected\""
