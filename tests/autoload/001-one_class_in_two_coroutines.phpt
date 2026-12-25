--TEST--
Autoload: a class that two coroutines need while its autoloader waits
--FILE--
<?php

use function Async\spawn;

require __DIR__ . '/wait_until_blocked.inc';

$second = null;

spl_autoload_register(static function (string $class) use (&$second): void {
    echo "autoload $class\n";
    wait_until_blocked($second);
    eval("class $class { const NAME = '$class'; }");
});

foreach ([
    'new' => static fn(): string => get_class(new Payment()),
    'class_exists' => static fn(): bool => class_exists('Order'),
    'constant' => static fn(): string => Invoice::NAME,
    'instanceof does not load' => static fn(): bool => new stdClass() instanceof Never,
] as $what => $need) {
    $first = spawn($need);
    $second = spawn($need);
    $outcomes = outcome($first) . ', ' . outcome($second);
    echo $what, ': ', $outcomes, "\n";
}

?>
--EXPECT--
autoload Payment
new: 'Payment', 'Payment'
autoload Order
class_exists: true, true
autoload Invoice
constant: 'Invoice', 'Invoice'
instanceof does not load: false, false
