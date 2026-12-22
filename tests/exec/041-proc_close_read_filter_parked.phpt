--TEST--
proc_close() while a coroutine is suspended in a read filter of the child's stdout
--SKIPIF--
<?php
if (!function_exists("proc_open")) echo "skip proc_open() is not available";
if (getenv('TEST_PHP_EXECUTABLE') === false) echo "skip no php executable defined";
?>
--FILE--
<?php

use function Async\spawn;
use function Async\await_all;
use function Async\suspend;

final class Sync
{
    public static bool $filterIn = false;
    public static bool $closed = false;
}

class Gate extends php_user_filter
{
    public function filter($in, $out, &$consumed, bool $closing): int
    {
        while ($bucket = stream_bucket_make_writeable($in)) {
            $consumed += $bucket->datalen;
            stream_bucket_append($out, $bucket);
        }

        Sync::$filterIn = true;

        while (!Sync::$closed) {
            suspend();
        }

        echo "filter leaves\n";

        return PSFS_PASS_ON;
    }

    public function onClose(): void
    {
        echo "onClose\n";
    }
}

stream_filter_register('gate', 'Gate');

$child = [getenv('TEST_PHP_EXECUTABLE'), '-n', '-r', 'echo "hello"; exit(7);'];
$process = proc_open($child, [1 => ['pipe', 'w']], $pipes);
stream_filter_append($pipes[1], 'gate', STREAM_FILTER_READ);

$reader = spawn(function () use ($pipes) {
    echo "fread: " . var_export(fread($pipes[1], 100), true) . "\n";
});

$closer = spawn(function () use ($process) {
    while (!Sync::$filterIn) {
        suspend();
    }

    echo "proc_close: " . proc_close($process) . "\n";
    Sync::$closed = true;
});

[, $exceptions] = await_all([$reader, $closer]);
echo "Exceptions: ", count($exceptions), "\n";

?>
--EXPECT--
proc_close: 7
filter leaves
onClose
fread: false
Exceptions: 0
