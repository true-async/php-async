--TEST--
Coroutine: destructors of what finally handlers captured may wait
--FILE--
<?php

use Async\Scope;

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

function handler(string $name): Closure
{
    $slow = new Slow($name);

    return function () use ($slow) { echo "finally\n"; };
}

spawn(function () { echo "body\n"; })->finally(handler('capture of a coroutine handler'));
delay(500);

$scope = new Scope();
$scope->finally(handler('capture of a scope handler'));
$scope->spawn(function () { echo "body\n"; });
unset($scope);
delay(500);

echo "end\n";

?>
--EXPECT--
body
finally
begins capture of a coroutine handler
ends capture of a coroutine handler
finally
begins capture of a scope handler
ends capture of a scope handler
end
