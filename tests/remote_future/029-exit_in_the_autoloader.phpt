--TEST--
RemoteFuture: exit() of an autoloader, called for the value of a thread, ends the script
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!function_exists('Async\spawn_thread')) die('skip spawn_thread not available');
?>
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use function Async\await;
use function Async\delay;
use function Async\spawn_thread;

spl_autoload_register(static function (string $class): void {
    echo "autoload $class\n";
    delay(5);
    exit("exit\n");
});

register_shutdown_function(static function (): void {
    echo "shutdown function\n";
});

$state = new FutureState();
$future = new Future($state);
$thread = spawn_thread(static function () use ($state): void {
    eval('class Payment { }');
    $state->complete(new Payment());
});

try {
    await($future);
    echo "not reached\n";
} finally {
    echo "finally\n";
}

?>
--EXPECT--
autoload Payment
exit
finally
shutdown function
