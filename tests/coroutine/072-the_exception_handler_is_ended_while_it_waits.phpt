--TEST--
set_exception_handler(): what ends the handler while it waits, and an exit() in it for an exception of the script
--SKIPIF--
<?php
if (!function_exists('proc_open')) die('skip proc_open() not available');
?>
--FILE--
<?php
/* The handler runs in the main coroutine. The cancellation that ends the main coroutine there is no exception of the
 * script: an exit() has set the status, and a failure is reported itself. */
use Async\Future;
use Async\FutureState;
use function Async\await;
use function Async\delay;
use function Async\spawn;
use function Async\suspend;

$scripts = [
    'exit() in a coroutine' => static function (): void {
        spawn(static fn() => exit(5));
        delay(3600000);
    },
    'exit() in a coroutine, and the handler goes on' => static function (): void {
        spawn(static fn() => exit(5));

        try {
            delay(3600000);
        } catch (Throwable $e) {
            echo 'caught ', $e->getMessage(), "\n";
        }
    },
    'exception in a coroutine' => static function (): void {
        spawn(static fn() => throw new LogicException('second'));
        delay(3600000);
    },
    'nothing can go on' => static fn() => await(new Future(new FutureState())),
    'exit() in the handler' => static fn() => exit(4),
];

if (isset($argv[1])) {
    set_exception_handler(static function (Throwable $e) use ($scripts, $argv): void {
        echo 'handler: ', $e->getMessage(), "\n";
        $scripts[$argv[1]]();
        echo "handler returns\n";
    });
    register_shutdown_function(static function (): void {
        echo "shutdown function\n";
    });

    if ($argv[2] === 'of the script') {
        /* It is told to end as well. */
        if ($argv[1] !== 'nothing can go on') {
            spawn(static function (): void {
                try {
                    delay(3600000);
                } finally {
                    suspend();
                    echo "other coroutine: finally\n";
                }
            });
            suspend();
        }

        throw new Exception('first');
    }

    spawn(static fn() => throw new Exception('first'));
    delay(3600000);
}

foreach (array_keys($scripts) as $name) {
    foreach (['of a coroutine', 'of the script'] as $whose) {
        echo "-- $name, for an exception $whose\n";
        $command = [PHP_BINARY, '-n', '-d', 'display_errors=1', '-d', 'html_errors=0', '-d', 'log_errors=0',
            '-d', 'async.debug_deadlock=0', __FILE__, $name, $whose];
        $process = proc_open($command, [1 => ['pipe', 'w'], 2 => ['redirect', 1]], $pipes);
        $output = stream_get_contents($pipes[1]);
        echo preg_replace(['/ in (?!waiting).*/', '/^(Stack trace:|#\d.*|  thrown)\n/m', '/^\R/m'], '', $output);
        echo 'status ', proc_close($process), "\n";
    }
}
?>
--EXPECT--
-- exit() in a coroutine, for an exception of a coroutine
handler: first
shutdown function
status 5
-- exit() in a coroutine, for an exception of the script
handler: first
other coroutine: finally
shutdown function
status 5
-- exit() in a coroutine, and the handler goes on, for an exception of a coroutine
handler: first
caught Graceful shutdown
handler returns
shutdown function
status 5
-- exit() in a coroutine, and the handler goes on, for an exception of the script
handler: first
caught Graceful shutdown
handler returns
other coroutine: finally
shutdown function
status 5
-- exception in a coroutine, for an exception of a coroutine
handler: first
Fatal error: Uncaught LogicException: second
shutdown function
status 255
-- exception in a coroutine, for an exception of the script
handler: first
other coroutine: finally
Fatal error: Uncaught LogicException: second
shutdown function
status 255
-- nothing can go on, for an exception of a coroutine
handler: first
Fatal error: Uncaught Async\DeadlockError: Deadlock detected: no active coroutines, 1 coroutines in waiting
shutdown function
status 255
-- nothing can go on, for an exception of the script
handler: first
Fatal error: Uncaught Async\DeadlockError: Deadlock detected: no active coroutines, 1 coroutines in waiting
shutdown function
status 255
-- exit() in the handler, for an exception of a coroutine
handler: first
shutdown function
status 4
-- exit() in the handler, for an exception of the script
handler: first
other coroutine: finally
shutdown function
status 4
