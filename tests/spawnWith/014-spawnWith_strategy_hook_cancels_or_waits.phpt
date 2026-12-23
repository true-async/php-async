--TEST--
Async\spawn_with: a hook of the strategy cancels the coroutine or its scope, waits or throws
--FILE--
<?php

use Async\Coroutine;
use Async\Scope;
use Async\SpawnStrategy;
use function Async\await;
use function Async\delay;
use function Async\spawn_with;
use function Async\suspend;

final class Strategy implements SpawnStrategy
{
    public ?Scope $scope;

    public function __construct(private ?Closure $before, private ?Closure $after = null, bool $hasScope = true)
    {
        $this->scope = $hasScope ? new Scope() : null;
    }

    public function provideScope(): ?Scope
    {
        return $this->scope;
    }

    public function beforeCoroutineEnqueue(Coroutine $coroutine, Scope $scope): array
    {
        echo "before\n";
        $this->before?->__invoke($coroutine, $scope, $this);

        return [];
    }

    public function afterCoroutineEnqueue(Coroutine $coroutine, Scope $scope): void
    {
        echo "after\n";
        $this->after?->__invoke($coroutine, $scope, $this);
    }
}

function run(string $name, Strategy $strategy): void
{
    echo "-- $name\n";

    try {
        echo await(spawn_with($strategy, static function (string $value): string {
            echo "task\n";

            try {
                delay(1);
            } catch (Async\AsyncCancellation $cancellation) {
                delay(1);
                echo "task cleaned up\n";
                throw $cancellation;
            }

            return $value;
        }, 'result')), "\n";
    } catch (Throwable $exception) {
        echo $exception::class, ': ', $exception->getMessage(), "\n";
    }

    delay(2);
}

$cancel = static fn(Coroutine $coroutine) => $coroutine->cancel();
$cancelScope = static fn(Coroutine $coroutine, Scope $scope) => $scope->cancel();
$dispose = static fn(Coroutine $coroutine, Scope $scope) => $scope->dispose();
$wait = static fn() => delay(5);
$throw = static fn() => throw new RuntimeException('from the hook');
$start = static fn() => suspend();
$both = static fn(Closure ...$steps) => static function (...$args) use ($steps): void {
    foreach ($steps as $step) {
        $step(...$args);
    }
};
$forget = static function (Coroutine $coroutine, Scope $scope, Strategy $strategy): void {
    $strategy->scope = null;
};

run('before: cancel the coroutine', new Strategy($cancel));
run('before: cancel the scope', new Strategy($cancelScope));
run('before: dispose the scope', new Strategy($dispose));
run('before: dispose the scope and wait', new Strategy($both($dispose, $wait)));
run('before: forget the scope', new Strategy($forget));
run('before: throw', new Strategy($throw));
run('before: cancel and throw', new Strategy($both($cancel, $throw)));
run('before: wait', new Strategy($wait));
run('after: wait', new Strategy(null, $wait));
run('after: dispose the scope and wait', new Strategy(null, $both($dispose, $wait)));
run('after: throw', new Strategy(null, $throw));
run('after: wait and throw', new Strategy(null, $both($wait, $throw)));
run('after: cancel and throw', new Strategy(null, $both($cancel, $throw)));
run('after: forget the scope and throw', new Strategy(null, $both($forget, $throw)));
run('after: the task is still cleaning up', new Strategy(null, $both($start, $cancel, $start, $throw)));
delay(20);
run('no scope', new Strategy(null, null, false));

$scope = new Scope();
await($scope->spawn(static fn() => run('no scope, inside a Scope', new Strategy(null, null, false))));

echo "end\n";
?>
--EXPECT--
-- before: cancel the coroutine
before
after
Async\AsyncCancellation: Coroutine cancelled
-- before: cancel the scope
before
after
Async\AsyncCancellation: Scope was cancelled
-- before: dispose the scope
before
after
Async\AsyncCancellation: Scope was cancelled
-- before: dispose the scope and wait
before
after
Async\AsyncCancellation: Scope was cancelled
-- before: forget the scope
before
after
Async\AsyncCancellation: Scope is being disposed due to object destruction
-- before: throw
before
RuntimeException: from the hook
-- before: cancel and throw
before
RuntimeException: from the hook
-- before: wait
before
after
task
result
-- after: wait
before
after
task
result
-- after: dispose the scope and wait
before
after
Async\AsyncCancellation: Scope was cancelled
-- after: throw
before
after
RuntimeException: from the hook
-- after: wait and throw
before
after
task
RuntimeException: from the hook
-- after: cancel and throw
before
after
RuntimeException: from the hook
-- after: forget the scope and throw
before
after
RuntimeException: from the hook
-- after: the task is still cleaning up
before
after
task
RuntimeException: from the hook
task cleaned up
-- no scope
Async\AsyncException: SpawnStrategy::provideScope() must return a Scope here: the current scope has no Scope object to pass to the strategy
-- no scope, inside a Scope
before
after
task
result
end
