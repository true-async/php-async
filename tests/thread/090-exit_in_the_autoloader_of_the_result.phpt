--TEST--
Thread: exit() of an autoloader, called for the result of a thread, ends the script
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!function_exists('Async\spawn_thread')) die('skip spawn_thread not available');
?>
--FILE--
<?php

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

$thread = spawn_thread(static function (): object {
    eval('class Payment { }');

    return new Payment();
});

await($thread);
echo "not reached\n";

?>
--EXPECT--
autoload Payment
exit
shutdown function
