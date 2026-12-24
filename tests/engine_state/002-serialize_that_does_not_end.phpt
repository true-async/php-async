--TEST--
An exception, a cancellation and a call in the middle of serialize() leave nothing to other coroutines
--FILE--
<?php

use Async\AsyncCancellation;
use function Async\{await, spawn, suspend};

require __DIR__ . '/../autoload/wait_until_blocked.inc';

class Item
{
    public function __construct(public string $name, public ?Closure $then = null)
    {
    }

    public function __serialize(): array
    {
        suspend();
        $this->then?->__invoke();

        return [$this->name];
    }

    public function __unserialize(array $data): void
    {
        suspend();
        $this->name = $data[0];
    }
}

$throws = spawn(fn () => serialize([new Item('a'), new Item('b', fn () => throw new Exception('refused')), new Item('c')]));
$never = new Async\Future(new Async\FutureState());
$never->ignore();
$cancelled = spawn(fn () => serialize([new Item('a'), new Item('b', fn () => await($never))]));
$lives = spawn(function () {
    for ($i = 0; $i < 5; $i++) {
        $items = [$item = new Item("x$i"), $item, new Item("y$i")];
        $copy = unserialize(serialize($items));
        echo $copy[0]->name, $copy[0] === $copy[1] ? ' same ' : ' different ', $copy[2]->name, "\n";
    }
});

wait_until_blocked($cancelled);
$cancelled->cancel(new AsyncCancellation('stop'));

await($lives);
echo outcome($throws), "\n";
echo outcome($cancelled), "\n";
echo serialize([new Item('last')]), "\n";
?>
--EXPECT--
x0 same y0
x1 same y1
x2 same y2
x3 same y3
x4 same y4
Exception: refused
Async\AsyncCancellation: stop
a:1:{i:0;O:4:"Item":1:{i:0;s:4:"last";}}
