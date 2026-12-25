--TEST--
Autoload: a cycle through a channel is ended before it becomes a deadlock
--FILE--
<?php

use Async\Channel;
use function Async\spawn;

require __DIR__ . '/wait_until_blocked.inc';

$channel = new Channel();

spl_autoload_register(static function (string $class) use ($channel): void {
    echo 'received ', $channel->recv(), "\n";
    eval("class $class { }");
});

$first = spawn(static fn(): bool => class_exists('Payment'));
$second = spawn(static function () use ($channel): bool {
    $found = class_exists('Payment');
    $channel->send('from the second: ' . var_export($found, true));
    return class_exists('Payment');
});

echo outcome($first), ' ', outcome($second), "\n";

?>
--EXPECT--
received from the second: false
true true
