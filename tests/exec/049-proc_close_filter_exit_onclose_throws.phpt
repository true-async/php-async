--TEST--
exit() in a write filter whose stream proc_close() has closed is not replaced by an exception of onClose()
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

/* It is dropped in favour of the exit, and its destructor still runs. */
class CloseError extends RuntimeException
{
    public function __destruct()
    {
        echo "CloseError destroyed\n";
    }
}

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

            exit(0);
        }

        return PSFS_PASS_ON;
    }

    public function onClose(): void
    {
        echo "onClose\n";
        throw new CloseError("from onClose");
    }
}

stream_filter_register('gate', 'Gate');

$child = [getenv('TEST_PHP_EXECUTABLE'), '-n', '-r', 'stream_get_contents(STDIN);'];
$process = proc_open($child, [0 => ['pipe', 'r']], $pipes);
stream_filter_append($pipes[0], 'gate', STREAM_FILTER_WRITE);

$writer = spawn(function () use ($pipes) {
    try {
        fwrite($pipes[0], 'hello');
    } catch (RuntimeException $e) {
        echo "caught: ", $e->getMessage(), "\n";
    }

    echo "not reached\n";
});

while (!Sync::$filterIn) {
    suspend();
}

echo "proc_close: " . proc_close($process) . "\n";
Sync::$closed = true;
await($writer);
echo "not reached\n";

?>
--EXPECT--
proc_close: 0
onClose
CloseError destroyed
