--TEST--
proc_close() while a coroutine is suspended in a write filter of the child's stdin, a socket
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

/* The child exits only at EOF on its stdin, so proc_close() must shut the
 * socket down while the filter is suspended, and the stream must outlive that filter call. */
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

        if (!$closing) {
            Sync::$filterIn = true;

            while (!Sync::$closed) {
                suspend();
            }

            echo "filter leaves\n";
        }

        return PSFS_PASS_ON;
    }

    public function onClose(): void
    {
        echo "onClose\n";
    }
}

stream_filter_register('gate', 'Gate');

$child = [getenv('TEST_PHP_EXECUTABLE'), '-n', '-r', 'exit(stream_get_contents(STDIN) === "" ? 7 : 8);'];
$process = proc_open($child, [0 => ['socket']], $pipes);
stream_filter_append($pipes[0], 'gate', STREAM_FILTER_WRITE);

$writer = spawn(function () use ($pipes) {
    echo "fwrite: " . var_export(fwrite($pipes[0], 'hello'), true) . "\n";
    echo "handle: " . get_resource_type($pipes[0]) . "\n";
});

$closer = spawn(function () use ($process) {
    while (!Sync::$filterIn) {
        suspend();
    }

    echo "proc_close: " . proc_close($process) . "\n";
    Sync::$closed = true;
});

[, $exceptions] = await_all([$writer, $closer]);
echo "Exceptions: ", count($exceptions), "\n";

?>
--EXPECT--
proc_close: 7
filter leaves
onClose
fwrite: false
handle: Unknown
Exceptions: 0
