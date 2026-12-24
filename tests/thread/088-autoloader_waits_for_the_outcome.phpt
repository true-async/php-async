--TEST--
Thread: an autoloader that waits, called for the result or the exception of a thread
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!function_exists('Async\spawn_thread')) die('skip spawn_thread not available');
?>
--FILE--
<?php

use Async\RemoteException;
use Async\Thread;
use function Async\await;
use function Async\delay;
use function Async\spawn;
use function Async\spawn_thread;

const CLASSES = [
    'Payment' => 'class Payment { public $list; }',
    'Refusal' => 'class Refusal extends Exception { }',
];

$thread = null;

spl_autoload_register(static function (string $class) use (&$thread): void {
    echo "autoload $class\n";
    delay(5);
    // The outcome is still in the memory of the other thread: nothing the collector may see.
    gc_collect_cycles();
    var_dump($thread->isCompleted(), $thread->getResult(), $thread->getException());
    eval(CLASSES[$class]);
});

function wait_for(Thread $thread): void
{
    try {
        $payment = await($thread);
        echo implode(' ', $payment->list), "\n";
    } catch (RemoteException $e) {
        echo get_class($e->getRemoteException()), ': ', $e->getMessage(), "\n";
    }
}

$code = implode(' ', CLASSES);

foreach (['Payment', 'Refusal'] as $class) {
    $thread = spawn_thread(static function () use ($class, $code): object {
        eval($code);

        if ($class === 'Refusal') {
            throw new Refusal('refused');
        }

        $payment = new Payment();
        $payment->list = [1, 2, 3];

        return $payment;
    });
    $first = spawn(wait_for(...), $thread);
    $second = spawn(wait_for(...), $thread);
    await($first);
    await($second);
    var_dump($thread->isCompleted());
}

?>
--EXPECT--
autoload Payment
bool(false)
NULL
NULL
1 2 3
1 2 3
bool(true)
autoload Refusal
bool(false)
NULL
NULL
Refusal: refused
Refusal: refused
bool(true)
