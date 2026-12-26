--TEST--
Thread: after exit() or a fatal error the process waits for its threads only for async.shutdown_grace
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!function_exists('proc_open')) die('skip proc_open() not available');
?>
--FILE--
<?php

use Async\ThreadPool;
use function Async\delay;
use function Async\spawn;
use function Async\spawn_thread;

const NEVER_ENDS = 'for (;;) usleep(1000);';
const ENDS_LATER = 'usleep(1500000); echo "the thread has ended\n";';

$cases = [
    'exit() of the script' => ['100', NEVER_ENDS, static fn() => exit(3)],
    'exit() in a coroutine' => ['100', NEVER_ENDS, static function (): void {
        spawn(static fn() => exit(4));
        delay(3600000);
    }],
    'exit() in a shutdown function' => ['100', NEVER_ENDS, static fn() => register_shutdown_function(static fn() => exit(5))],
    'fatal error' => ['100', NEVER_ENDS, static fn() => eval('class Twice {} class Twice {}')],
    'uncaught exception' => ['100', NEVER_ENDS, static fn() => throw new Exception()],
    'a task of a ThreadPool' => ['100', NEVER_ENDS, static fn() => exit(6)],
    'the thread ends in time' => ['60000', ENDS_LATER, static fn() => exit(7)],
    'no limit' => ['0', ENDS_LATER, static fn() => exit(8)],
    'the script reaches its end' => ['100', ENDS_LATER, static fn() => null],
];

if (isset($argv[1])) {
    [$grace, $code, $end] = $cases[$argv[1]];
    ini_set('async.shutdown_grace', $grace);
    $body = static function () use ($code): void {
        eval($code);
    };

    if ($argv[1] === 'a task of a ThreadPool') {
        $pool = new ThreadPool(1);
        $pool->submit($body);
    } else {
        $thread = spawn_thread($body);
    }

    delay(200);
    $end();

    return;
}

foreach (array_keys($cases) as $name) {
    $command = [PHP_BINARY, '-n', '-d', 'display_errors=0', '-d', 'log_errors=0', __FILE__, $name];
    $process = proc_open($command, [1 => ['pipe', 'w'], 2 => ['redirect', 1]], $pipes);
    $guard = spawn(static function () use ($process): void {
        delay(30000);
        echo "it has not ended\n";
        proc_terminate($process, 9);
    });
    $output = stream_get_contents($pipes[1]);
    $guard->cancel();
    echo "-- $name\n", $output, 'status ', proc_close($process), "\n";
}
?>
--EXPECT--
-- exit() of the script
1 thread(s) did not end within async.shutdown_grace after the end of the script
status 3
-- exit() in a coroutine
1 thread(s) did not end within async.shutdown_grace after the end of the script
status 4
-- exit() in a shutdown function
1 thread(s) did not end within async.shutdown_grace after the end of the script
status 5
-- fatal error
1 thread(s) did not end within async.shutdown_grace after the end of the script
status 255
-- uncaught exception
1 thread(s) did not end within async.shutdown_grace after the end of the script
status 255
-- a task of a ThreadPool
1 thread(s) did not end within async.shutdown_grace after the end of the script
status 6
-- the thread ends in time
the thread has ended
status 7
-- no limit
the thread has ended
status 8
-- the script reaches its end
the thread has ended
status 0
