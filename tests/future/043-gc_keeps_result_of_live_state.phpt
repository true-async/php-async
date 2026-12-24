--TEST--
Future: the garbage collector frees no result that a FutureState or another Future still has
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use function Async\suspend;

class Result
{
    public array $links = [];
    public string $value = 'alive';

    public function __destruct()
    {
        echo "result freed\n";
    }
}

function collect(): void
{
    gc_collect_cycles();
    // The collector works in a coroutine of its own.
    suspend();
    suspend();
}

foreach ([1, 2] as $count) {
    echo "Futures in the cycle: $count\n";
    $state = new FutureState();
    $result = new Result();

    for ($i = 0; $i < $count; $i++) {
        $result->links[] = new Future($state);
    }

    $state->complete($result);
    unset($result);
    collect();
    echo (new Future($state))->await()->value, "\n";

    unset($state);
    collect();
}

echo "The FutureState is in the cycle, a Future outside\n";
$state = new FutureState();
$future = new Future($state);
$result = new Result();
$result->links = [$state, new Future($state)];
$state->complete($result);
unset($result, $state);
collect();
echo $future->await()->value, "\n";
unset($future);
collect();

echo "end\n";

?>
--EXPECT--
Futures in the cycle: 1
alive
result freed
Futures in the cycle: 2
alive
result freed
The FutureState is in the cycle, a Future outside
alive
result freed
end
