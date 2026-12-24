--TEST--
Coroutine: destructors of arguments and results wait when the script is over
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

coroutine_context()->set('key', new Slow('context of the main coroutine'));
spawn(fn($argument) => new Slow('result'), new Slow('argument'));
echo "end\n";

?>
--EXPECT--
end
begins context of the main coroutine
begins argument
ends context of the main coroutine
ends argument
begins result
ends result
