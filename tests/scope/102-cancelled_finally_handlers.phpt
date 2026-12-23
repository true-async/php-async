--TEST--
Scope: cancelled finally() handlers are not a failure
--FILE--
<?php

use Async\Scope;
use function Async\current_coroutine;
use function Async\delay;

foreach ([1, 2] as $count) {
    $parent = new Scope();
    $parent->setExceptionHandler(static function (Scope $scope, $coroutine, Throwable $e): void {
        echo 'reported: ', $e::class, "\n";
    });
    $parent->spawn(static function (): void {
        delay(10);
        echo "the sibling goes on\n";
    });

    $child = Scope::inherit($parent);
    $child->spawn(static function () use ($count): void {
        for ($i = 0; $i < $count; $i++) {
            current_coroutine()->finally(static fn() => delay(60000));
        }
    });
    delay(1);
    $child->cancel();
    delay(20);
}

$scope = new Scope();

for ($i = 1; $i <= 2; $i++) {
    $scope->finally(static function () use ($i): void {
        try {
            delay(60000);
        } finally {
            echo "handler $i cancelled\n";
        }
    });
}

unset($scope);
delay(1);
echo "exit\n";
exit(0);

?>
--EXPECT--
the sibling goes on
the sibling goes on
exit
handler 1 cancelled
handler 2 cancelled
