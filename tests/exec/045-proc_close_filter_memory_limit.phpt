--TEST--
Memory limit error in a write filter whose stream proc_close() closed meanwhile
--SKIPIF--
<?php
if (!function_exists("proc_open")) echo "skip proc_open() is not available";
if (getenv('TEST_PHP_EXECUTABLE') === false) echo "skip no php executable defined";
if (getenv("USE_ZEND_ALLOC") === "0") echo "skip Zend MM disabled";
?>
--INI--
memory_limit=128M
--FILE--
<?php

use function Async\spawn;
use function Async\await;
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

        if (!$closing) {
            Sync::$filterIn = true;

            while (!Sync::$closed) {
                suspend();
            }

            str_repeat("x", 200_000_000);
        }

        return PSFS_PASS_ON;
    }

    public function onClose(): void
    {
        echo "onClose\n";
    }
}

stream_filter_register('gate', 'Gate');

$child = [getenv('TEST_PHP_EXECUTABLE'), '-n', '-r', 'stream_get_contents(STDIN);'];
$process = proc_open($child, [0 => ['pipe', 'r']], $pipes);
stream_filter_append($pipes[0], 'gate', STREAM_FILTER_WRITE);

$writer = spawn(function () use ($pipes) {
    echo "fwrite: " . var_export(fwrite($pipes[0], 'hello'), true) . "\n";
});

while (!Sync::$filterIn) {
    suspend();
}

echo "proc_close: " . proc_close($process) . "\n";
Sync::$closed = true;
await($writer);
echo "not reached\n";

?>
--EXPECTF--
proc_close: 0

Fatal error: Allowed memory size of %d bytes exhausted%s
