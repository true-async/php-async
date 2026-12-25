--TEST--
Async\spawn_with: the task has failed when the waiting hook is cancelled or calls exit()
--FILE--
<?php

use Async\AsyncCancellation;
use Async\Coroutine;
use Async\Scope;
use Async\SpawnStrategy;
use function Async\delay;
use function Async\spawn_with;

final class Waits implements SpawnStrategy
{
    private Scope $scope;

    public function __construct(private Closure $after)
    {
        $this->scope = new Scope();
    }

    public function provideScope(): ?Scope
    {
        return $this->scope;
    }

    public function beforeCoroutineEnqueue(Coroutine $coroutine, Scope $scope): array
    {
        return [];
    }

    public function afterCoroutineEnqueue(Coroutine $coroutine, Scope $scope): void
    {
        ($this->after)();
    }
}

$failed = 0;
$fail = static function () use (&$failed): void {
    $failed++;
    throw new LogicException('from the task');
};

$scope = new Scope();
$waiting = false;
$scope->spawn(static function () use ($fail): void {
    try {
        spawn_with(new Waits(static fn() => delay(60000)), $fail);
    } catch (LogicException $exception) {
        echo $exception->getMessage(), ', previous: ', $exception->getPrevious()::class, "\n";
    }
});
$scope->spawn(static function () use (&$waiting): void {
    try {
        $waiting = true;
        delay(60000);
    } catch (AsyncCancellation $cancellation) {
        echo 'neighbour, previous: ', get_debug_type($cancellation->getPrevious()), "\n";
    }
});

// Cancelled before they start, the coroutines would do nothing.
while ($failed < 1 || !$waiting) {
    delay(1);
}

$scope->cancel();
delay(100);

try {
    spawn_with(new Waits(static function () use (&$failed): void {
        while ($failed < 2) {
            delay(1);
        }

        exit("exit\n");
    }), $fail);
} catch (LogicException) {
    echo "must not run\n";
}

echo "must not run\n";
?>
--EXPECT--
from the task, previous: Async\AsyncCancellation
neighbour, previous: null
exit
