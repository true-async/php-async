--TEST--
ThreadChannel: two coroutines receive objects of a class whose autoloader waits
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!function_exists('Async\spawn_thread')) die('skip spawn_thread not available');
?>
--FILE--
<?php

use Async\ThreadChannel;
use function Async\await;
use function Async\delay;
use function Async\spawn;
use function Async\spawn_thread;

$receiving = 0;

spl_autoload_register(static function (string $class) use (&$receiving): void {
    echo "autoload $class\n";

    while ($receiving < 2) {
        delay(1);
    }

    eval("class $class { public \$value; }");
});

$channel = new ThreadChannel(2);
await(spawn_thread(static function () use ($channel): void {
    eval('class Payment { public function __construct(public $value) { } }');
    $channel->send(new Payment(1));
    $channel->send(new Payment(2));
}));

$receive = static function () use ($channel, &$receiving): void {
    $receiving++;
    $payment = $channel->recv();
    echo 'received ', $payment->value, "\n";
};

$first = spawn($receive);
$second = spawn($receive);
await($first);
await($second);

?>
--EXPECT--
autoload Payment
received 1
received 2
