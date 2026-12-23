--TEST--
Scope: a second failure in a scope that the first one cancelled goes to the handler above
--FILE--
<?php

use Async\Scope;
use Async\TaskGroup;
use function Async\delay;

$log = [];
$server = new Scope();
$server->setChildScopeExceptionHandler(static function (Scope $scope, $coroutine, Throwable $e) use (&$log): void {
    $errors = $e instanceof Async\CompositeException ? $e->getExceptions() : [$e];
    $log[] = implode(', ', array_map(static fn($e) => $e->getMessage(), $errors));
});

$request = Scope::inherit($server);
$request->spawn(static function (): void {
    $first = new TaskGroup();
    $first->spawn(static fn() => throw new RuntimeException('mirror 1 is down'));
    $second = new TaskGroup();
    $second->spawn(static fn() => throw new RuntimeException('mirror 2 is down'));
    delay(1);
});
delay(20);
sort($log);
echo implode("\n", $log), "\n";
echo "the server goes on\n";

?>
--EXPECT--
mirror 1 is down
mirror 2 is down
the server goes on
