--TEST--
Coroutine: exit() in a coroutine lets the destructors of what it holds end
--FILE--
<?php

use function Async\coroutine_context;
use function Async\delay;
use function Async\spawn;

class Slow
{
    public function __construct(public string $name) {}

    public function __destruct()
    {
        echo "begins $this->name\n";
        delay(2);
        echo "ends $this->name\n";
    }
}

spawn(function ($argument) {
    coroutine_context()->set('key', new Slow('context'));
    echo "exit\n";
    exit(0);
}, new Slow('argument'));
delay(10000);
echo "never\n";

?>
--EXPECT--
exit
begins argument
ends argument
begins context
ends context
