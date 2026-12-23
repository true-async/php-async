--TEST--
proc_close() from a filter of the child's own pipe is refused in a coroutine too
--SKIPIF--
<?php
if (!function_exists("proc_open")) echo "skip proc_open() is not available";
if (getenv('TEST_PHP_EXECUTABLE') === false) echo "skip no php executable defined";
?>
--FILE--
<?php

use function Async\spawn;
use function Async\await;

class Closer extends php_user_filter
{
    private bool $tried = false;

    public function filter($in, $out, &$consumed, bool $closing): int
    {
        if (!$this->tried) {
            $this->tried = true;
            echo "from the filter: " . proc_close($this->params) . "\n";
        }

        while ($bucket = stream_bucket_make_writeable($in)) {
            $consumed += $bucket->datalen;
            stream_bucket_append($out, $bucket);
        }

        return PSFS_PASS_ON;
    }
}

stream_filter_register('closer', 'Closer');

await(spawn(function () {
    $child = [getenv('TEST_PHP_EXECUTABLE'), '-n', '-r', 'echo "hello"; exit(7);'];
    $process = proc_open($child, [1 => ['pipe', 'w']], $pipes);
    stream_filter_append($pipes[1], 'closer', STREAM_FILTER_READ, $process);

    echo "fread: " . fread($pipes[1], 100) . "\n";
    echo "after it: " . proc_close($process) . "\n";
}));

?>
--EXPECTF--
Warning: proc_close(): Cannot close the process, as one of its pipes must not be manually closed in %s on line %d
from the filter: -1
fread: hello
after it: 7
