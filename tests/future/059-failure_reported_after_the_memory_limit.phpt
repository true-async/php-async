--TEST--
Future: a failure that nobody took is reported while the memory limit ends the coroutine that holds the Future
--SKIPIF--
<?php
if (getenv('USE_ZEND_ALLOC') === '0') die('skip Zend MM disabled');
?>
--FILE--
<?php

use Async\Future;
use function Async\spawn;
use function Async\suspend;

set_exception_handler(static function (): void {
    echo "handler must not be called\n";
});
spawn(static function (): void {
    $future = Future::failed(new RuntimeException('lost'));
    str_repeat('x', PHP_INT_MAX - 100);
});
suspend();
echo "not reached\n";

?>
--EXPECTF--
Fatal error: Allowed memory size of %d bytes exhausted%s in %s on line %d

Warning: Uncaught RuntimeException: lost in %s on line 11
