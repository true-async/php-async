--TEST--
Coroutine: a destructor of an argument or a result that never ends is cut off by the shutdown
--INI--
async.shutdown_grace=50
--FILE--
<?php

use function Async\delay;
use function Async\spawn;

class Endless
{
    public function __construct(public string $name) {}

    public function __destruct()
    {
        echo "begins $this->name\n";

        while (true) {
            try {
                delay(100000);
            } catch (Throwable $exception) {
                echo $this->name, ': ', $exception::class, "\n";
            }
        }
    }
}

spawn(fn() => new Endless('result'));
spawn(fn($argument) => 1, new Endless('argument'));
delay(5);
echo "exit\n";
exit(0);

?>
--EXPECT--
begins result
begins argument
exit
argument: Async\AsyncCancellation
result: Async\AsyncCancellation

Warning: 2 coroutine(s) did not end within async.shutdown_grace after the shutdown cancellation and are terminated in Unknown on line 0
