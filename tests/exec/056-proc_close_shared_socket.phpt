--TEST--
proc_close() under a suspended filter does not cut off another process that shares the socket
--SKIPIF--
<?php
if (!function_exists("proc_open")) echo "skip proc_open() is not available";
if (getenv('TEST_PHP_EXECUTABLE') === false) echo "skip no php executable defined";
if (PHP_OS_FAMILY === 'Windows') echo "skip proc_open() on Windows does not take a socket stream as a descriptor";
?>
--FILE--
<?php

use function Async\spawn;
use function Async\await;
use function Async\suspend;

/* The second process writes to the first one's stdin after PHP has closed its
 * own copy of that socket. */
final class Sync
{
    public static bool $filterIn = false;
    public static bool $closed = false;
}

class Gate extends php_user_filter
{
    public function filter($in, $out, &$consumed, bool $closing): int
    {
        if (!$closing) {
            Sync::$filterIn = true;

            while (!Sync::$closed) {
                suspend();
            }
        }

        while ($bucket = stream_bucket_make_writeable($in)) {
            $consumed += $bucket->datalen;
            stream_bucket_append($out, $bucket);
        }

        return PSFS_PASS_ON;
    }
}

stream_filter_register('gate', 'Gate');

$php = getenv('TEST_PHP_EXECUTABLE');
$reader = proc_open([$php, '-n', '-r', 'exit(strlen(stream_get_contents(STDIN)));'], [0 => ['socket']], $readerPipes);
$writer = proc_open(
    [$php, '-n', '-r', 'stream_get_contents(STDIN); exit(fwrite(STDOUT, "late") === 4 ? 0 : 1);'],
    [0 => ['pipe', 'r'], 1 => $readerPipes[0]],
    $writerPipes
);

stream_filter_append($readerPipes[0], 'gate', STREAM_FILTER_WRITE);

$parked = spawn(fn() => fwrite($readerPipes[0], 'hello'));

while (!Sync::$filterIn) {
    suspend();
}

$closer = spawn(fn() => proc_close($reader));

for ($i = 0; $i < 5; $i++) {
    suspend();
}

fclose($writerPipes[0]);
echo "writer: " . proc_close($writer) . "\n";
echo "reader: " . await($closer) . "\n";
Sync::$closed = true;
echo "fwrite: " . var_export(await($parked), true) . "\n";

?>
--EXPECT--
writer: 0
reader: 4
fwrite: false
