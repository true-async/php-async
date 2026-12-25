--TEST--
Coroutine: where the exception goes of a destructor that has waited
--FILE--
<?php

use Async\AsyncCancellation;
use Async\Scope;

use function Async\await;
use function Async\delay;
use function Async\spawn;
use function Async\suspend;

class Slow
{
    public function __construct(public string $name) {}

    public function __destruct()
    {
        echo "begins $this->name\n";
        delay(60000);
        echo "ends $this->name\n";
    }
}

class Throwing
{
    public function __destruct()
    {
        delay(2);
        throw new Exception('from the destructor');
    }
}

/* Of an argument: into the coroutine, as from a variable of its function. */
try {
    var_dump(await(spawn(fn($argument) => 5, new Throwing())));
} catch (Exception $exception) {
    echo "awaiter: ", $exception->getMessage(), "\n";
}

/* Of a result nobody took: to the scope, not to a coroutine that has nothing to do with it. */
$scope = new Scope();
$scope->setExceptionHandler(function ($scope, $coroutine, $exception) {
    echo "handler: ", $exception->getMessage(), "\n";
});
$scope->spawn(fn() => new Throwing());
delay(500);

/* A cancellation comes while the destructor waits: again as with a variable. */
$coroutine = spawn(fn($argument) => 5, new Slow('cancelled'));

/* Cancelled before it starts, it would let the destructor end. */
while (!$coroutine->isStarted()) {
    suspend();
}

$coroutine->cancel();

try {
    var_dump(await($coroutine));
} catch (AsyncCancellation) {
    echo "cancelled\n";
}

echo "end\n";

?>
--EXPECT--
awaiter: from the destructor
handler: from the destructor
begins cancelled
cancelled
end
