--TEST--
Scope: weak references and WeakMap entries go with the Scope object
--FILE--
<?php
/* They kept pointing to the freed memory, which the next Scope takes. */
use Async\Scope;
use function Async\suspend;

final class Value
{
    public function __destruct()
    {
        echo "the value goes\n";
    }
}

function check(string $name, WeakReference $reference, WeakMap $map): void
{
    $next = new Scope();
    echo "$name: ", get_debug_type($reference->get()), ', ', count($map), ' entries, the next scope has ',
        isset($map[$next]) ? 'the data of this one' : 'none', "\n";
}

$constructors = [
    'new Scope()' => static fn() => new Scope(),
    'Scope::inherit()' => static fn() => Scope::inherit(),
];

foreach ($constructors as $name => $constructor) {
    $scope = $constructor();
    $reference = WeakReference::create($scope);
    $map = new WeakMap();
    $map[$scope] = new Value();
    unset($scope);
    check($name, $reference, $map);
}

/* The script has dropped its object, and the handler gets one made for the call. */
$reference = null;
$map = new WeakMap();
(static function () use (&$reference, $map): void {
    $scope = (new Scope())->allowZombies();
    $scope->setExceptionHandler(static function (Scope $scope) use (&$reference, $map): void {
        $reference = WeakReference::create($scope);
        $map[$scope] = new Value();
    });
    $scope->spawn(static function (): void {
        suspend();
        throw new RuntimeException();
    });
    suspend();
})();

while ($reference === null) {
    suspend();
}

check('of an exception handler', $reference, $map);
?>
--EXPECT--
the value goes
new Scope(): null, 0 entries, the next scope has none
the value goes
Scope::inherit(): null, 0 entries, the next scope has none
the value goes
of an exception handler: null, 0 entries, the next scope has none
