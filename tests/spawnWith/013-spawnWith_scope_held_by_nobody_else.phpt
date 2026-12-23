--TEST--
Async\spawn_with: provideScope() returns a Scope that nobody else holds
--INI--
zend.exception_ignore_args=0
--FILE--
<?php
/* The Scope object goes when spawn_with() returns, and its coroutines are cancelled, as with
 * (new Scope())->spawn(). */

use Async\Scope;
use Async\ScopeProvider;
use function Async\await;
use function Async\delay;
use function Async\spawn_with;

final class Provider implements ScopeProvider
{
    public function __construct(private Closure $create) {}

    public function provideScope(): ?Scope
    {
        return ($this->create)();
    }
}

final class ByReference implements ScopeProvider
{
    private ?Scope $scope = null;

    public function &provideScope(): ?Scope
    {
        $this->scope ??= new Scope();

        return $this->scope;
    }
}

final class WaitingDestructor
{
    public function __destruct()
    {
        echo "destructor of an argument\n";
        delay(1);
        echo "it ends\n";
    }
}

function result(string $name, Closure $spawn): void
{
    echo "$name: ";

    try {
        echo await($spawn()), "\n";
    } catch (Throwable $exception) {
        echo $exception::class, ': ', $exception->getMessage(), "\n";
    }
}

$task = static fn(): string => 'ran';
$create = static fn(): Scope => new Scope();
$inherit = static fn(): Scope => Scope::inherit();
$finally = static function (): Scope {
    $scope = new Scope();
    $scope->finally(static function (): void {
        echo "finally of the scope\n";
    });

    return $scope;
};

result('spawn()', static fn() => $create()->spawn($task));
result('new Scope()', static fn() => spawn_with(new Provider($create), $task));
result('Scope::inherit()', static fn() => spawn_with(new Provider($inherit), $task));
result('spawn(), finally()', static fn() => $finally()->spawn($task));
delay(1);
result('finally()', static fn() => spawn_with(new Provider($finally), $task));
delay(1);

$byReference = new ByReference();
result('by reference', static fn() => spawn_with($byReference, $task));

spawn_with(new Provider($create), $task, new WaitingDestructor());
delay(20);

echo "end\n";
?>
--EXPECT--
spawn(): Async\AsyncCancellation: Scope is being disposed due to object destruction
new Scope(): Async\AsyncCancellation: Scope is being disposed due to object destruction
Scope::inherit(): Async\AsyncCancellation: Scope is being disposed due to object destruction
spawn(), finally(): finally of the scope
Async\AsyncCancellation: Scope is being disposed due to object destruction
finally(): finally of the scope
Async\AsyncCancellation: Scope is being disposed due to object destruction
by reference: ran
destructor of an argument
it ends
end
