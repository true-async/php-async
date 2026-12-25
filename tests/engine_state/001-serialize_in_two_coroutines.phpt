--TEST--
serialize() and unserialize() in several coroutines whose magic methods wait
--FILE--
<?php

use function Async\{await, spawn, suspend};

/* Each object takes its own time, so that the calls of the coroutines end in any order. */
function pass(string $name): void
{
    for ($i = crc32($name) % 4; $i > 0; $i--) {
        suspend();
    }
}

class Node
{
    public array $links = [];

    public function __construct(public string $name)
    {
    }

    public function __serialize(): array
    {
        pass($this->name);

        return ['name' => $this->name, 'links' => $this->links];
    }

    public function __unserialize(array $data): void
    {
        pass($data['name']);
        ['name' => $this->name, 'links' => $this->links] = $data;
    }
}

class Old
{
    public $peer;

    public function __construct(public string $name)
    {
    }

    public function __sleep(): array
    {
        pass($this->name);

        return ['name', 'peer'];
    }

    public function __wakeup(): void
    {
        pass($this->name);
        $this->name .= '!';
    }
}

/* A structure with back references, of a size of its own in each coroutine. */
function structure(int $number): array
{
    $values = [];

    for ($i = 0; $i < $number; $i++) {
        $node = new Node("n$number.$i");
        $old = new Old("o$number.$i");
        $old->peer = $node;
        $node->links = [$node, $old, ...array_slice($values, -2)];
        $values[] = $node;
        $values[] = $old;
    }

    return $values;
}

function check(int $number): string
{
    $values = structure($number);
    $string = serialize($values);
    $copy = unserialize($string);

    foreach ($copy as $i => $value) {
        if ($value instanceof Node) {
            if ($value->name !== $values[$i]->name || $value->links[0] !== $value || $value->links[1] !== $copy[$i + 1]) {
                return "wrong node $i";
            }
        } elseif ($value->name !== $values[$i]->name . '!' || $value->peer !== $copy[$i - 1]) {
            return "wrong object $i";
        }
    }

    return 'ok ' . md5($string);
}

$alone = array_map(check(...), range(1, 5));
$coroutines = array_map(fn (int $number) => spawn(check(...), $number), range(1, 5));
$together = array_map(fn ($coroutine) => await($coroutine), $coroutines);

var_dump($together === $alone, substr($alone[0], 0, 3));

/* The options of unserialize() are those of the call. */
$string = serialize([new Node('a'), new Old('b')]);
$all = spawn(fn () => unserialize($string));
$none = spawn(fn () => unserialize($string, ['allowed_classes' => ['Node']]));
$flat = spawn(function () use ($string) {
    suspend();

    return @unserialize($string, ['max_depth' => 1]);
});

echo implode(' ', array_map(get_class(...), await($all))), "\n";
echo implode(' ', array_map(get_class(...), await($none))), "\n";
var_dump(await($flat));

/* The next call, with nobody else at work. */
echo serialize([new Node('last'), [2]]), "\n";
?>
--EXPECT--
bool(true)
string(3) "ok "
Node Old
Node __PHP_Incomplete_Class
bool(false)
a:2:{i:0;O:4:"Node":2:{s:4:"name";s:4:"last";s:5:"links";a:0:{}}i:1;a:1:{i:0;i:2;}}
