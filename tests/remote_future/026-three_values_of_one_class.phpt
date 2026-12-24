--TEST--
RemoteFuture: three values of a class that is unknown here arrive while its autoloader waits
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

$calls = 0;
$fails = false;
$open = false;

spl_autoload_register(static function (string $class) use (&$calls, &$fails, &$open): void {
    $call = ++$calls;
    echo "autoload $class, call $call\n";

    // Until all the values are here.
    while (!$open) {
        delay(1);
    }

    if ($fails) {
        throw new LogicException("call $call has no $class");
    }

    eval("class $class { public \$value; }");
});

function wait_for_three(string $class): void
{
    global $open;
    $open = false;
    $waiting = $threads = [];

    foreach ([1, 2, 3] as $value) {
        $state = new FutureState();
        $future = new Future($state);
        $waiting[] = spawn(static function () use ($future): void {
            try {
                $value = await($future);
                echo 'value ', $value->value, "\n";
            } catch (Async\ThreadTransferException $e) {
                echo $e->getMessage(), ': ', $e->getPrevious()->getMessage(), "\n";
            }
        });
        $threads[] = spawn_thread(static function () use ($state, $class, $value): void {
            eval("class $class { public function __construct(public \$value) { } }");
            $state->complete(new $class($value));
        });
        // The end of a thread comes to the event loop after its value.
        await($threads[array_key_last($threads)]);
    }

    $open = true;

    foreach ($waiting as $coroutine) {
        await($coroutine);
    }
}

wait_for_three('Payment');
$fails = true;
$calls = 0;
wait_for_three('Unknown');

?>
--EXPECT--
autoload Payment, call 1
value 1
value 2
value 3
autoload Unknown, call 1
autoload Unknown, call 2
autoload Unknown, call 3
Failed to load the result of another thread: call 1 has no Unknown
Failed to load the result of another thread: call 2 has no Unknown
Failed to load the result of another thread: call 3 has no Unknown
