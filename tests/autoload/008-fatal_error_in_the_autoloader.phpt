--TEST--
Autoload: after a fatal error in an autoloader that others wait for the class can still be loaded
--FILE--
<?php

use function Async\spawn;

require __DIR__ . '/wait_until_blocked.inc';

$second = null;
$fails = true;

spl_autoload_register(static function (string $class) use (&$second, &$fails): void {
    if ($fails) {
        $fails = false;
        wait_until_blocked($second);
        eval('class Twice { } class Twice { }');
    }

    eval("class $class { }");
});

register_shutdown_function(static function (): void {
    echo "\nshutdown: ", var_export(class_exists('Payment'), true), "\n";
});

$first = spawn(static fn(): bool => class_exists('Payment'));
$second = spawn(static function (): void {
    class_exists('Payment');
    echo "not reached\n";
});

Async\await($second);
echo "not reached\n";

?>
--EXPECTF--
Fatal error: Cannot redeclare class Twice (previously declared in %s) in %s on line %d
%A
shutdown: true
