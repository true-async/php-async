--TEST--
stream_filter_prepend() whose onCreate() returns while proc_close() is suspended in the closing flush
--SKIPIF--
<?php
if (!function_exists("proc_open")) echo "skip proc_open() is not available";
if (getenv('TEST_PHP_EXECUTABLE') === false) echo "skip no php executable defined";
?>
--FILE--
<?php

use function Async\spawn;
use function Async\await;
use function Async\suspend;

/* The stream is closed for a newcomer as soon as the close starts. */
final class Sync
{
    public static bool $creating = false;
    public static bool $flushing = false;
    public static bool $added = false;
}

class SlowFlush extends php_user_filter
{
    public function filter($in, $out, &$consumed, bool $closing): int
    {
        Sync::$flushing = true;

        while (!Sync::$added) {
            suspend();
        }

        return PSFS_PASS_ON;
    }
}

class SlowCreate extends php_user_filter
{
    public function onCreate(): bool
    {
        Sync::$creating = true;

        while (!Sync::$flushing) {
            suspend();
        }

        return true;
    }

    public function filter($in, $out, &$consumed, bool $closing): int
    {
        echo "not reached\n";

        return PSFS_PASS_ON;
    }
}

stream_filter_register('flush', 'SlowFlush');
stream_filter_register('create', 'SlowCreate');

$child = [getenv('TEST_PHP_EXECUTABLE'), '-n', '-r', 'exit(stream_get_contents(STDIN) === "" ? 7 : 8);'];
$process = proc_open($child, [0 => ['pipe', 'r']], $pipes);
stream_filter_append($pipes[0], 'flush', STREAM_FILTER_WRITE);

$adder = spawn(function () use ($pipes) {
    $filter = stream_filter_prepend($pipes[0], 'create', STREAM_FILTER_WRITE);
    Sync::$added = true;
    echo "stream_filter_prepend: " . var_export($filter, true) . "\n";
});

while (!Sync::$creating) {
    suspend();
}

echo "proc_close: " . proc_close($process) . "\n";
await($adder);

?>
--EXPECT--
stream_filter_prepend: false
proc_close: 7
