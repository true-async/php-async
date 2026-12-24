--TEST--
Coroutine: a destructor of an argument may wait, however the coroutine ends
--FILE--
<?php

use Async\Scope;

use function Async\delay;
use function Async\spawn;
use function Async\spawn_with;
use function Async\suspend;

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

class Task
{
    public function __invoke(Slow $argument): void
    {
        echo "body\n";
    }
}

spawn(function ($argument) { echo "body\n"; }, new Slow('argument'));
delay(500);

spawn(function ($first, ...$rest) { echo "body\n"; }, first: new Slow('named'), extra: new Slow('extra named'));
delay(500);

spawn([new Task, '__invoke'], new Slow('argument of a method'));
delay(500);

$scope = new Scope();
spawn_with($scope, function ($argument) { echo "body\n"; }, new Slow('argument of spawn_with'));
delay(500);

$scope->spawn(function ($argument) { delay(10000); }, new Slow('argument of a cancelled one'));
suspend();
$scope->cancel();
delay(500);

echo "end\n";

?>
--EXPECT--
body
begins argument
ends argument
body
begins named
ends named
begins extra named
ends extra named
body
begins argument of a method
ends argument of a method
body
begins argument of spawn_with
ends argument of spawn_with
begins argument of a cancelled one
ends argument of a cancelled one
end
