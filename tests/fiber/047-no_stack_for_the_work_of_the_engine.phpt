--TEST--
The work of the engine that is done in coroutines does not fail for want of a stack
--FILE--
<?php

use function Async\await;
use function Async\delay;
use function Async\spawn;
use function Async\suspend;

class Cycle
{
    public $self;

    public function __construct()
    {
        $this->self = $this;
    }

    public function __destruct()
    {
        echo "destructor in a cycle\n";
    }
}

$gate = new Async\FutureState;
$future = new Async\Future($gate);

for ($i = 0; $i < 6; $i++) {
    spawn(function () use ($future) {
        await($future);
    });
}

suspend();
ini_set('fiber.stack_size', '1K');

$coroutine = spawn(fn() => 'never');
$coroutine->finally(function () {
    echo "finally handler\n";
});

try {
    await($coroutine);
} catch (Exception $exception) {
    echo get_class($exception), "\n";
}

delay(1);

$state = new Async\FutureState;
$mapped = (new Async\Future($state))->map(fn($value) => $value * 2);
$state->complete(21);
var_dump(await($mapped));

Async\iterate([1, 2], function ($value) {
    echo "iterate: $value\n";
});

/* Nothing collects it now, and nobody is told. */
new Cycle;
gc_collect_cycles();
delay(1);

$pool = new Async\Pool(fn() => 'resource', healthcheck: fn() => true, healthcheckInterval: 1);
delay(5);
var_dump($pool->acquire());

$gate->complete(null);
delay(1);
echo "there are fibers again\n";
gc_collect_cycles();
delay(1);
echo "end\n";

?>
--EXPECT--
finally handler
Exception
int(42)
iterate: 1
iterate: 2
string(8) "resource"
there are fibers again
destructor in a cycle
end
