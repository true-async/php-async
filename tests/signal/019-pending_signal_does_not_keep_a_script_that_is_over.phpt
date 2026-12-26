--TEST--
signal(): a signal that nobody waits for does not keep a script whose coroutines have ended, a callback of map() does
--SKIPIF--
<?php
if (!function_exists('proc_open')) die('skip proc_open() not available');
if (PHP_OS_FAMILY === 'Windows') die('skip proc_terminate() sends no signal on Windows');
?>
--FILE--
<?php

use Async\Signal;
use function Async\await;
use function Async\await_any_or_fail;
use function Async\delay;
use function Async\signal;
use function Async\spawn;

$scripts = [
    'the other signal of await_any_or_fail()' => static function (): void {
        $GLOBALS['signals'] = [signal(Signal::SIGINT), signal(Signal::SIGTERM)];
        echo "ready\n";
        echo await_any_or_fail($GLOBALS['signals'])->name, "\n";
    },
    'map()' => static function (): void {
        $GLOBALS['signals'] = signal(Signal::SIGTERM)->map(static function (Signal $signal): void {
            echo "map(): $signal->name\n";
        });
        $GLOBALS['signals']->ignore();
        echo "ready\n";
    },
    'map() and exit()' => static function (): void {
        $GLOBALS['signals'] = signal(Signal::SIGINT)->map(static fn() => print("must not be called\n"));
        $GLOBALS['signals']->ignore();
        spawn(static function (): void {
            await(signal(Signal::SIGTERM));
            exit(3);
        });
        echo "ready\n";
        delay(3600000);
    },
];

if (isset($argv[1])) {
    register_shutdown_function(static function (): void {
        echo "shutdown function\n";
    });
    $scripts[$argv[1]]();

    return;
}

foreach (array_keys($scripts) as $name) {
    echo "-- $name\n";
    /* A debug build names the Future of a map() that was never called as a leak, on stderr. */
    $process = proc_open([PHP_BINARY, '-n', __FILE__, $name], [1 => ['pipe', 'w'], 2 => ['file', '/dev/null', 'w']], $pipes);
    $guard = spawn(static function () use ($process): void {
        delay(20000);
        echo "it has not ended\n";
        proc_terminate($process, 9);
    });
    echo fgets($pipes[1]);
    delay(50);
    proc_terminate($process, 15);
    echo stream_get_contents($pipes[1]);
    $guard->cancel();
    echo 'status ', proc_close($process), "\n";
}
?>
--EXPECT--
-- the other signal of await_any_or_fail()
ready
SIGTERM
shutdown function
status 0
-- map()
ready
map(): SIGTERM
shutdown function
status 0
-- map() and exit()
ready
shutdown function
status 3
