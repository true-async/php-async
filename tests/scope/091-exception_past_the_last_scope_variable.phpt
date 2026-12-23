--TEST--
Scope: an exception that leaves the function holding the last reference to a Scope reaches the caller
--FILE--
<?php

use Async\Scope;
use function Async\delay;
use function Async\suspend;

final class Flush
{
    public function __destruct()
    {
        throw new LogicException('from a destructor');
    }
}

function run(string $name, Closure $function): void
{
    echo "$name: ";

    try {
        $function();
        echo "returned\n";
    } catch (RuntimeException $exception) {
        echo $exception->getMessage(), ', previous: ', get_debug_type($exception->getPrevious()), "\n";
    } catch (LogicException $exception) {
        echo $exception->getMessage(), ', previous: ', $exception->getPrevious()->getMessage(), "\n";
    }

    delay(5);
}

run('empty', static function (): void {
    $scope = new Scope();
    throw new RuntimeException('from the function');
});

run('finally()', static function (): void {
    $scope = new Scope();
    $scope->finally(static function (): void {
        echo "finally of the scope\n";
    });
    throw new RuntimeException('from the function');
});

run('waiting coroutine', static function (): void {
    $scope = new Scope();
    $scope->spawn(static function (): void {
        try {
            delay(10000);
        } catch (Async\AsyncCancellation $cancellation) {
            echo $cancellation->getMessage(), "\n";
        }
    });
    suspend();
    throw new RuntimeException('from the function');
});

run('coroutine that has not started', static function (): void {
    $scope = new Scope();
    $scope->spawn(static function (): void {
        echo "must not run\n";
    });
    throw new RuntimeException('from the function');
});

run('allowZombies()', static function (): void {
    $scope = (new Scope())->allowZombies();
    $scope->spawn(static function (): void {
        delay(1);
        echo "the zombie ends\n";
    });
    suspend();
    throw new RuntimeException('from the function');
});

run('child scope', static function (): void {
    $scope = new Scope();
    $child = Scope::inherit($scope);
    $child->finally(static function (): void {
        echo "finally of the child\n";
    });
    $child->spawn(static fn() => delay(10000));
    suspend();
    throw new RuntimeException('from the function');
});

run('exception handler', static function (): void {
    $scope = new Scope();
    $scope->setExceptionHandler(static function (): void {
        echo "must not run\n";
    });
    $scope->finally(static function (): void {
        echo "finally of the scope\n";
    });
    throw new RuntimeException('from the function');
});

run('disposal that throws', static function (): void {
    $flush = new Flush();
    $scope = new Scope();
    $scope->setExceptionHandler(static function () use ($flush): void {});
    unset($flush);
    throw new RuntimeException('from the function');
});

run('failed TaskGroup', static function (): void {
    $group = new Async\TaskGroup(scope: new Scope());
    $group->spawn(static fn() => throw new DomainException('from the task'));
    delay(1);
    throw new RuntimeException('from the function');
});

echo "end\n";
?>
--EXPECT--
empty: from the function, previous: null
finally(): from the function, previous: null
finally of the scope
waiting coroutine: from the function, previous: null
Scope is being disposed due to object destruction
coroutine that has not started: from the function, previous: null
allowZombies(): from the function, previous: null
the zombie ends
child scope: from the function, previous: null
finally of the child
exception handler: from the function, previous: null
finally of the scope
disposal that throws: from a destructor, previous: from the function
failed TaskGroup: from the function, previous: null
end
