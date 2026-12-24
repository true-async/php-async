--TEST--
Autoload: a lookup in a Fiber and one for an autoloader called in a Fiber do not wait
--FILE--
<?php

// The event loop stays alive: nothing here is a deadlock of the whole script.
$over = false;
$alive = Async\spawn(static function () use (&$over): void {
    while (!$over) {
        Async\delay(1);
    }
});

spl_autoload_register(static function (string $class): void {
    if (Fiber::getCurrent() !== null) {
        Fiber::suspend("autoload $class");
    } else {
        $fiber = new Fiber(static fn(): bool => class_exists($class));
        $fiber->start();
        echo 'in the Fiber: ', var_export($fiber->getReturn(), true), "\n";
    }

    eval("class $class { }");
});

$fiber = new Fiber(static fn(): bool => class_exists('Payment'));
echo $fiber->start(), "\n";
echo 'outside: ', var_export(class_exists('Payment'), true), "\n";
$fiber->resume();
echo 'returned: ', var_export($fiber->getReturn(), true), "\n";

$found = class_exists('Order');
echo 'outside: ', var_export($found, true), "\n";

$over = true;

?>
--EXPECT--
autoload Payment
outside: false
returned: true
in the Fiber: false
outside: true
