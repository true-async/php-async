--TEST--
proc_close() while the main script is suspended in a filter that made the first Async call, on a socket
--SKIPIF--
<?php
if (!function_exists("proc_open")) echo "skip proc_open() is not available";
if (getenv('TEST_PHP_EXECUTABLE') === false) echo "skip no php executable defined";
?>
--FILE--
<?php

use function Async\spawn;
use function Async\await;

/* fwrite() starts before any coroutine exists, and the scheduler starts while
 * it runs. The stream is protected as if the main coroutine had been there
 * from the beginning. */
class Closer extends php_user_filter
{
    public function filter($in, $out, &$consumed, bool $closing): int
    {
        while ($bucket = stream_bucket_make_writeable($in)) {
            $consumed += $bucket->datalen;
            stream_bucket_append($out, $bucket);
        }

        if (!$closing) {
            $process = $this->params;
            echo "proc_close: " . await(spawn(fn() => proc_close($process))) . "\n";
            echo "filter leaves\n";
        }

        return PSFS_PASS_ON;
    }

    public function onClose(): void
    {
        echo "onClose\n";
    }
}

stream_filter_register('closer', 'Closer');

$child = [getenv('TEST_PHP_EXECUTABLE'), '-n', '-r', 'exit(stream_get_contents(STDIN) === "" ? 7 : 8);'];
$process = proc_open($child, [0 => ['socket']], $pipes);
stream_filter_append($pipes[0], 'closer', STREAM_FILTER_WRITE, $process);

echo "fwrite: " . var_export(fwrite($pipes[0], 'hello'), true) . "\n";
echo "handle: " . get_resource_type($pipes[0]) . "\n";

?>
--EXPECT--
proc_close: 7
filter leaves
onClose
fwrite: false
handle: Unknown
