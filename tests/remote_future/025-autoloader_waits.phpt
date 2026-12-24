--TEST--
RemoteFuture: an autoloader that waits, called for the value of another thread, delays the value and does not lose it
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
use function Async\spawn;
use function Async\spawn_thread;

const CLASSES = [
    'Payment' => 'class Payment { public $value; }',
    'Refusal' => 'class Refusal extends Exception { }',
];

spl_autoload_register(static function (string $class): void {
    echo "autoload $class\n";
    delay(5);
    eval(CLASSES[$class]);
});

foreach (['complete', 'error'] as $method) {
    $state = new FutureState();
    $future = new Future($state);
    $waiting = [];

    for ($i = 0; $i < 4; $i++) {
        $waiting[] = spawn(static function () use ($future, $i): void {
            try {
                $value = await($future);
                echo $i, ' got ', get_class($value), ' ', $value->value, "\n";
            } catch (Refusal $e) {
                echo $i, ' got ', get_class($e), ' ', $e->getMessage(), "\n";
            }
        });
    }

    $code = implode(' ', CLASSES);
    $thread = spawn_thread(static function () use ($state, $method, $code): void {
        eval($code);

        if ($method === 'complete') {
            $payment = new Payment();
            $payment->value = 5;
            $state->complete($payment);
        } else {
            $state->error(new Refusal('refused'));
        }
    });

    foreach ($waiting as $coroutine) {
        await($coroutine);
    }

    await($thread);
}

?>
--EXPECT--
autoload Payment
0 got Payment 5
1 got Payment 5
2 got Payment 5
3 got Payment 5
autoload Refusal
0 got Refusal refused
1 got Refusal refused
2 got Refusal refused
3 got Refusal refused
