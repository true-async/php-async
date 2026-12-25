--TEST--
A serialize() inside Serializable::serialize() shares the back references of its own coroutine only
--INI--
error_reporting=E_ALL & ~E_DEPRECATED
--FILE--
<?php

use function Async\{await, spawn, suspend};

class Pair implements Serializable
{
    public function __construct(public $left, public $right)
    {
    }

    public function serialize()
    {
        suspend();
        $left = serialize($this->left);
        suspend();

        return strlen($left) . ':' . $left . serialize($this->right);
    }

    public function unserialize($data)
    {
        [$length, $rest] = explode(':', $data, 2);
        suspend();
        $this->left = unserialize(substr($rest, 0, (int) $length));
        suspend();
        $this->right = unserialize(substr($rest, (int) $length));
    }
}

class Value
{
    public function __construct(public $name)
    {
    }
}

function roundtrip(string $name, int $depth): string
{
    $value = new Value($name);
    $pair = new Pair($value, $value);

    for ($i = 0; $i < $depth; $i++) {
        $pair = new Pair($pair, $value);
    }

    $string = serialize($pair);
    $copy = unserialize($string);
    $value = $copy->right;

    while ($copy instanceof Pair) {
        if ($copy->right !== $value) {
            return 'another object';
        }

        $copy = $copy->left;
    }

    return ($copy === $value ? 'same ' : 'another ') . $value->name . ' ' . substr_count($string, 'O:5') . ' ' . md5($string);
}

$alone = [];

for ($i = 0; $i < 5; $i++) {
    $alone[] = roundtrip("v$i", $i);
}

$coroutines = [];

for ($i = 0; $i < 5; $i++) {
    $coroutines[] = spawn(roundtrip(...), "v$i", $i);
}

foreach ($coroutines as $i => $coroutine) {
    $result = await($coroutine);
    echo substr($result, 0, 9), ' ', var_export($result === $alone[$i], true), "\n";
}
?>
--EXPECT--
same v0 1 true
same v1 1 true
same v2 1 true
same v3 1 true
same v4 1 true
