--TEST--
RemoteFuture: an autoloader that waits and throws rejects the Future, and cancels nobody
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

spl_autoload_register(static function (string $class): void {
    delay(5);
    throw new LogicException("no $class");
});

$over = false;
$neighbour = spawn(static function () use (&$over): string {
    while (!$over) {
        delay(1);
    }

    return 'the neighbour lives';
});

foreach (['complete', 'error'] as $method) {
    $state = new FutureState();
    $future = new Future($state);
    $thread = spawn_thread(static function () use ($state, $method): void {
        eval('class Payment { } class Refusal extends Exception { }');
        $method === 'complete' ? $state->complete(new Payment()) : $state->error(new Refusal('refused'));
    });

    try {
        await($future);
    } catch (Async\ThreadTransferException $e) {
        echo $e->getMessage(), ' <- ', get_class($e->getPrevious()), ': ', $e->getPrevious()->getMessage(), "\n";
    }

    await($thread);
}

$over = true;
echo await($neighbour), "\n";

?>
--EXPECT--
Failed to load the result of another thread <- LogicException: no Payment
Refusal: refused <- LogicException: no Refusal
the neighbour lives
