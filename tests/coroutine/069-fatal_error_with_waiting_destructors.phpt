--TEST--
Coroutine: no destructor of an argument or a result runs after a fatal error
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
    eval('class Slow {}');
}, new Slow('argument'));
delay(10000);
echo "never\n";

?>
--EXPECTF--
Fatal error: Cannot redeclare class Slow %a
