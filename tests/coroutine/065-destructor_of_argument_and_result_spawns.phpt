--TEST--
Coroutine: a destructor of an argument or a result may spawn a coroutine and await it
--FILE--
<?php

use function Async\await;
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

class Spawning
{
    public function __construct(public string $name) {}

    public function __destruct()
    {
        echo "begins $this->name\n";
        await(spawn(function ($argument) { delay(1); echo "child\n"; }, new Slow("child of $this->name")));
        echo "ends $this->name\n";
    }
}

spawn(fn($argument) => new Spawning('result'), new Spawning('argument'));
delay(500);
echo "end\n";

?>
--EXPECT--
begins argument
child
begins child of argument
ends child of argument
ends argument
begins result
child
begins child of result
ends child of result
ends result
end
