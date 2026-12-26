--TEST--
FileSystemWatcher: an open watcher does not keep a script whose coroutines have ended, and is there for those that go on
--SKIPIF--
<?php
if (!function_exists('proc_open')) die('skip proc_open() not available');
?>
--FILE--
<?php

use Async\FileSystemWatcher;
use function Async\delay;
use function Async\spawn;

$ends = [
    'the script ends' => static fn() => delay(1),
    'exit() in a coroutine' => static function (): void {
        spawn(static fn() => exit(3));
        delay(3600000);
    },
    'exit() of the script' => static function (): void {
        delay(1);
        exit(3);
    },
    'uncaught exception' => static function (): void {
        spawn(static fn() => throw new Exception('failure'));
        delay(3600000);
    },
    'fatal error' => static function (): void {
        delay(1);
        eval('class Twice {}');
        eval('class Twice {}');
    },
    'a coroutine goes on' => static function (): void {
        spawn(static function (): void {
            delay(50);
            file_put_contents($GLOBALS['directory'] . '/file', '');
        });
        spawn(static function (): void {
            foreach ($GLOBALS['watcher'] as $event) {
                /* kqueue does not name the file. */
                echo in_array($event->filename, ['file', null], true) ? "change of the file\n" : "change of $event->filename\n";
                break;
            }
        });
    },
];

if (isset($argv[1])) {
    $directory = $argv[2];
    $watcher = new FileSystemWatcher($directory);
    register_shutdown_function(static function (): void {
        echo "shutdown function\n";
    });
    $ends[$argv[1]]();

    return;
}

$directory = sys_get_temp_dir() . '/async_fsw_end_' . getmypid();
mkdir($directory);

foreach (array_keys($ends) as $name) {
    echo "-- $name\n";
    $command = [PHP_BINARY, '-n', '-d', 'display_errors=1', '-d', 'html_errors=0', '-d', 'log_errors=0', __FILE__, $name, $directory];
    $process = proc_open($command, [1 => ['pipe', 'w'], 2 => ['redirect', 1]], $pipes);
    $guard = spawn(static function () use ($process): void {
        delay(20000);
        echo "it has not ended\n";
        proc_terminate($process, 9);
    });
    $output = stream_get_contents($pipes[1]);
    $guard->cancel();
    echo preg_replace(['/ in \S+(:| on line )\d+$| \(previously.*/m', '/^(Stack trace:|#\d.*|  thrown)\n/m', '/^\R/m'], '', $output);
    echo 'status ', proc_close($process), "\n";
}

@unlink("$directory/file");
rmdir($directory);
?>
--EXPECT--
-- the script ends
shutdown function
status 0
-- exit() in a coroutine
shutdown function
status 3
-- exit() of the script
shutdown function
status 3
-- uncaught exception
Fatal error: Uncaught Exception: failure
shutdown function
status 255
-- fatal error
Fatal error: Cannot redeclare class Twice
shutdown function
status 255
-- a coroutine goes on
change of the file
shutdown function
status 0
