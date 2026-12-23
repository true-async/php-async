--TEST--
Async\spawn_with: a coroutine that beforeCoroutineEnqueue() refused by throwing is over for all who know it
--INI--
zend.exception_ignore_args=0
--FILE--
<?php

use Async\Coroutine;
use Async\Scope;
use Async\SpawnStrategy;
use function Async\await;
use function Async\delay;
use function Async\spawn;
use function Async\spawn_with;

final class Refuse implements SpawnStrategy
{
    public ?Coroutine $refused = null;

    public function __construct(public Scope $scope) {}

    public function provideScope(): ?Scope
    {
        return $this->scope;
    }

    public function beforeCoroutineEnqueue(Coroutine $coroutine, Scope $scope): array
    {
        $this->refused = $coroutine;
        delay(20);
        throw new RuntimeException('refused');
    }

    public function afterCoroutineEnqueue(Coroutine $coroutine, Scope $scope): void
    {
        echo "must not run\n";
    }
}

$scope = new Scope();
$scope->spawn(static fn() => delay(5));
$waiters = [];

foreach ([1, 2] as $number) {
    $waiters[] = spawn(static function () use ($scope, $number): void {
        $scope->awaitCompletion(Async\timeout(5000));
        echo "waiter $number\n";
    });
}

$strategy = new Refuse($scope);

try {
    spawn_with($strategy, static function (): void {
        echo "must not run\n";
    });
} catch (RuntimeException $exception) {
    echo $exception->getMessage(), "\n";
}

array_map(await(...), $waiters);
var_dump($strategy->refused->isCancelled());
echo 'line ', $strategy->refused->getSpawnFileAndLine()[1], "\n";

$scope->dispose();
delay(1);
var_dump($strategy->refused->isCompleted());

echo "end\n";
?>
--EXPECT--
refused
waiter 1
waiter 2
bool(true)
line 49
bool(true)
end
