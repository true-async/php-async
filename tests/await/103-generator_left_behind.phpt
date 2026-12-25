--TEST--
await functions: what a generator does after the wait has ended, and what it yields before
--FILE--
<?php

use Async\Future;
use Async\Scope;
use function Async\await_all;
use function Async\await_all_or_fail;
use function Async\await_any_of_or_fail;
use function Async\await_any_or_fail;
use function Async\delay;
use function Async\spawn;

echo "its exception goes to the scope that awaited\n";
$scope = new Scope();
$scope->setExceptionHandler(static function (Scope $scope, $coroutine, Throwable $e): void {
    echo '  handler: ', $e->getMessage(), "\n";
});
$scope->spawn(static function (): void {
    $first = await_any_or_fail((static function (): Generator {
        yield spawn(static fn() => 'first');
        yield spawn(static fn() => null);
        delay(5);
        throw new RuntimeException('source failed');
    })());
    echo "  $first\n";
});
delay(300);

echo "its finally block can wait\n";
$first = await_any_or_fail((static function (): Generator {
    try {
        yield spawn(static fn() => 'first');
        yield spawn(static fn() => null);
        delay(5);
        yield spawn(static fn() => null);
    } finally {
        echo "  cleanup starts\n";
        delay(1);
        echo "  cleanup ends\n";
    }
})());
echo "  $first\n";
delay(300);

echo "a failed item after enough results\n";
$source = static function (): Generator {
    yield Future::completed('first');
    yield Future::failed(new RuntimeException('second failed'))->ignore();
};
echo '  ', json_encode([await_any_or_fail($source()), await_any_of_or_fail(1, $source())]), "\n";

echo "an item ends while the generator waits\n";
$source = static function (): Generator {
    foreach ([1, 2, 3] as $i) {
        yield spawn(static function () use ($i): int {
            delay(3);
            return $i;
        });
        delay(2);
    }
};
echo '  ', json_encode([await_all_or_fail($source()), await_all($source())]), "\n";

echo "an array with something else in it\n";
$task = spawn(static function (): string {
    delay(2);
    return 'late';
});

try {
    await_all_or_fail([$task, 'not awaitable']);
} catch (Async\AsyncException $e) {
    echo '  ', $e->getMessage(), "\n";
}

delay(300);

?>
--EXPECT--
its exception goes to the scope that awaited
  first
  handler: source failed
its finally block can wait
  first
  cleanup starts
  cleanup ends
a failed item after enough results
  ["first",["first"]]
an item ends while the generator waits
  [[1,2,3],[[1,2,3],[]]]
an array with something else in it
  Expected item to be an Async\Awaitable object
