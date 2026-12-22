--TEST--
Coroutine: the destructor of an argument may suspend when the coroutine was cancelled before it started
--FILE--
<?php

use function Async\delay;
use function Async\spawn;

class Slow
{
    public function __destruct()
    {
        echo "destructor begins\n";
        delay(10);
        echo "destructor ends\n";
    }
}

echo "-- cancelled before it started\n";
spawn(static fn(Slow $argument) => print("must not start\n"), new Slow())->cancel();
delay(50);

echo "-- the same, with a captured object\n";
$captured = new Slow();
$coroutine = spawn(static function () use ($captured): void {
    echo "must not start\n";
});
unset($captured);
$coroutine->cancel();
delay(50);
var_dump($coroutine->isStarted(), $coroutine->isCompleted());
?>
--EXPECT--
-- cancelled before it started
destructor begins
destructor ends
-- the same, with a captured object
destructor begins
destructor ends
bool(false)
bool(true)
