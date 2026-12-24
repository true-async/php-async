--TEST--
RemoteFuture: the script ends, or is shut down, while an autoloader waits for the value of a thread
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!function_exists('Async\spawn_thread')) die('skip spawn_thread not available');
?>
--FILE--
<?php

use Async\AsyncCancellation;
use Async\Future;
use Async\FutureState;
use function Async\await;
use function Async\delay;
use function Async\graceful_shutdown;
use function Async\spawn;
use function Async\spawn_thread;
use function Async\suspend;

$loading = 0;
$over = false;

spl_autoload_register(static function (string $class) use (&$loading, &$over): void {
    echo "autoload $class\n";
    $loading++;

    try {
        while (!$over || $class === 'Endless') {
            delay(1);
        }
    } catch (AsyncCancellation $e) {
        echo "autoloader of $class: ", $e->getMessage(), "\n";
        throw $e;
    }

    eval("class $class { public \$value; }");
});

function start(string $class): Future
{
    $state = new FutureState();
    spawn_thread(static function () use ($state, $class): void {
        eval("class $class { public \$value = 5; }");
        $state->complete(new $class());
    });

    return new Future($state);
}

start('Payment')->map(static function ($payment): void {
    // The main script is over.
    echo 'map: ', $payment->value, "\n";

    spawn(static function (): void {
        try {
            await(start('Endless'));
        } catch (AsyncCancellation $e) {
            echo 'waiting: ', $e->getMessage(), "\n";
        }
    });

    while ($GLOBALS['loading'] < 2) {
        delay(1);
    }

    graceful_shutdown();
})->ignore();

while ($loading < 1) {
    delay(1);
}

$over = true;
echo "end of the script\n";

?>
--EXPECTREGEX--
autoload Payment
end of the script
map: 5
autoload Endless
(waiting: Graceful shutdown
autoloader of Endless: Graceful shutdown|autoloader of Endless: Graceful shutdown
waiting: Graceful shutdown)
