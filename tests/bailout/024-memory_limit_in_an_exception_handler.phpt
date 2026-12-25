--TEST--
Memory limit in an exception handler of a scope: one fatal error, not an exit()
--SKIPIF--
<?php
if (getenv('USE_ZEND_ALLOC') === '0') die('skip Zend MM disabled');
?>
--INI--
memory_limit=16M
--FILE--
<?php

use Async\Future;
use Async\Scope;
use function Async\delay;

register_shutdown_function(static function (): void {
    echo "shutdown function\n";
});
set_exception_handler(static function (): void {
    echo "must not be called\n";
});
$scope = new Scope();
$scope->setExceptionHandler(static function (Scope $scope, $coroutine, Throwable $e): void {
    echo 'handler: ', $e->getMessage(), "\n";
    str_repeat('x', 100_000_000);
    echo "must not go on\n";
});
$scope->spawn(static fn() => Future::failed(new RuntimeException('failure')));
delay(10000);
echo "must not go on\n";
?>
--EXPECTF--
handler: failure

Fatal error: Allowed memory size of 16777216 bytes exhausted%s in %s on line %d
shutdown function
