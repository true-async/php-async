--TEST--
RemoteFuture: an autoloader that waits is called for an object that was sent while it was encoded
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
    eval("class $class { public \$value; public \$part; }");
});

$state = new FutureState();
$future = new Future($state);
$thread = spawn_thread(static function () use ($state): void {
    // The engine marks the object that it is encoding, and the value is a copy of it.
    eval('class Payment { public $value = 5; public $part; }
    class Part implements JsonSerializable {
        public function jsonSerialize(): mixed { $GLOBALS["send"](); return 1; }
    }');
    $payment = new Payment();
    $payment->part = new Part();
    $GLOBALS['send'] = static fn() => $state->complete($payment);
    json_encode($payment);
});

$payment = await($future);
echo get_class($payment), ' ', $payment->value, "\n";
await($thread);

?>
--EXPECT--
autoload Payment
autoload Part
Payment 5
