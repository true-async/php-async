--TEST--
Coroutine: destructors of what the context and the exception hold may wait
--FILE--
<?php

use Async\AsyncCancellation;
use Async\Scope;

use function Async\coroutine_context;
use function Async\delay;
use function Async\protect;
use function Async\spawn;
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

class CancellationWithProperty extends AsyncCancellation
{
    public ?Slow $property = null;
}

class Failure extends Exception
{
    public ?Slow $property = null;
}

spawn(function () {
    coroutine_context()->set('key', new Slow('context value'))->set(new Slow('context key'), 1);
});
delay(500);

$coroutine = spawn(fn() => delay(10000));
suspend();
$cancellation = new CancellationWithProperty();
$cancellation->property = new Slow('cancellation');
$coroutine->cancel($cancellation);
unset($coroutine, $cancellation);
delay(500);

$coroutine = spawn(fn() => protect(fn() => delay(2)));
suspend();
$cancellation = new CancellationWithProperty();
$cancellation->property = new Slow('deferred cancellation');
$coroutine->cancel($cancellation);
unset($coroutine, $cancellation);
delay(500);

$scope = new Scope();
$scope->setExceptionHandler(function () { echo "handler\n"; });
$scope->spawn(function () {
    $failure = new Failure();
    $failure->property = new Slow('exception');
    throw $failure;
});
delay(500);

echo "end\n";

?>
--EXPECT--
begins context value
ends context value
begins context key
ends context key
begins cancellation
ends cancellation
begins deferred cancellation
ends deferred cancellation
handler
begins exception
ends exception
end
