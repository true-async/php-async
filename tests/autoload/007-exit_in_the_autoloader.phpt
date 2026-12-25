--TEST--
Autoload: exit() in an autoloader that another coroutine waits for
--FILE--
<?php

use function Async\spawn;

require __DIR__ . '/wait_until_blocked.inc';

$second = null;
$exits = true;

spl_autoload_register(static function (string $class) use (&$second, &$exits): void {
    if ($exits) {
        $exits = false;
        wait_until_blocked($second);
        echo "exit\n";
        exit(3);
    }

    eval("class $class { }");
});

register_shutdown_function(static function (): void {
    echo 'shutdown: ', var_export(class_exists('Payment'), true), "\n";
});

$first = spawn(static fn(): bool => class_exists('Payment'));
$second = spawn(static function (): void {
    try {
        class_exists('Payment');
        echo "not reached\n";
    } catch (Async\AsyncCancellation $e) {
        echo "the second is cancelled\n";
    }
});

Async\await($first);
echo "not reached\n";

?>
--EXPECT--
exit
the second is cancelled
shutdown: true
