--TEST--
Coroutine: an awaiter gets the result after the destructors of the arguments, and a scope waits for those of the result too
--FILE--
<?php

use Async\Scope;

use function Async\await;
use function Async\delay;
use function Async\spawn;
use function Async\timeout;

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

$coroutine = spawn(function ($argument) { return 5; }, new Slow('argument'));
var_dump($coroutine->isCompleted());
var_dump(await($coroutine));
echo "awaited\n";

/* The handle is kept, the argument is not. */
$weak = null;
$coroutine = spawn(function ($argument) use (&$weak) { $weak = WeakReference::create($argument); }, new stdClass());
await($coroutine);
var_dump($weak->get());

$scope = new Scope();
$scope->spawn(fn($argument) => new Slow('result'), new Slow('argument'));
$scope->awaitCompletion(timeout(5000));
echo "scope is over\n";

$coroutine = spawn(fn() => new Slow('awaited result'));
await($coroutine);
echo "awaited\n";
unset($coroutine);
echo "end\n";

?>
--EXPECT--
bool(false)
begins argument
ends argument
int(5)
awaited
NULL
begins argument
ends argument
begins result
ends result
scope is over
awaited
begins awaited result
ends awaited result
end
