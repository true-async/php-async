--TEST--
Future: the exception of a Future in a garbage cycle is reported once
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use Async\Scope;
use function Async\await;
use function Async\suspend;

function settle(): void
{
    for ($i = 0; $i < 10; $i++) {
        suspend();
    }
}

class Service
{
    private ?Future $job = null;

    public function start(int $number): FutureState
    {
        $state = new FutureState();
        $this->job = (new Future($state))->map(function () use ($number): never {
            throw new RuntimeException("job $number " . str_repeat('.', 100));
        });

        return $state;
    }
}

$reported = [];
$scope = new Scope();
$scope->setExceptionHandler(static function ($scope, $coroutine, Throwable $e) use (&$reported): void {
    $reported[] = $e->getMessage();
});
await($scope->spawn(static function (): void {
    for ($i = 1; $i <= 3; $i++) {
        $service = new Service();
        $service->start($i)->complete(1);
    }

    settle();
}));
gc_collect_cycles();
settle();
sort($reported);
echo implode("\n", $reported), "\n";
echo "end\n";

?>
--EXPECT--
job 1 ....................................................................................................
job 2 ....................................................................................................
job 3 ....................................................................................................
end
