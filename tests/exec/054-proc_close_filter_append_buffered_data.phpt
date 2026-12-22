--TEST--
proc_close() inside stream_filter_append() that passes the buffered data through the new filter
--SKIPIF--
<?php
if (!function_exists("proc_open")) echo "skip proc_open() is not available";
if (getenv('TEST_PHP_EXECUTABLE') === false) echo "skip no php executable defined";
?>
--FILE--
<?php

use function Async\spawn;
use function Async\await;

/* The closed stream is freed when the append leaves it, and the filter that
 * the append could not add is freed once. */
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
        }

        return PSFS_PASS_ON;
    }

    public function onClose(): void
    {
        echo "onClose\n";
    }
}

stream_filter_register('closer', 'Closer');

function run(): void
{
    $child = [getenv('TEST_PHP_EXECUTABLE'), '-n', '-r', 'echo "first\nsecond\n";'];
    $process = proc_open($child, [1 => ['pipe', 'w']], $pipes);
    echo fgets($pipes[1]);
    $filter = stream_filter_append($pipes[1], 'closer', STREAM_FILTER_READ, $process);
    echo "stream_filter_append: " . var_export($filter, true) . "\n";
    echo "handle: " . get_resource_type($pipes[1]) . "\n";
}

echo "main script\n";
run();
echo "coroutine\n";
await(spawn(run(...)));

?>
--EXPECT--
main script
first
proc_close: 0
onClose
stream_filter_append: false
handle: Unknown
coroutine
first
proc_close: 0
onClose
stream_filter_append: false
handle: Unknown
