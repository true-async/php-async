--TEST--
proc_close() while onCreate() of a filter being added to the child's stdin is suspended
--SKIPIF--
<?php
if (!function_exists("proc_open")) echo "skip proc_open() is not available";
if (getenv('TEST_PHP_EXECUTABLE') === false) echo "skip no php executable defined";
?>
--FILE--
<?php

use function Async\spawn;
use function Async\await;

/* The stream must outlive onCreate(), the filter must not be added to it, and
 * the child, which exits at EOF on its stdin, must not wait for onCreate(). */
class Closer extends php_user_filter
{
    public function onCreate(): bool
    {
        $process = $this->params;
        echo "proc_close: " . await(spawn(fn() => proc_close($process))) . "\n";

        return true;
    }

    public function filter($in, $out, &$consumed, bool $closing): int
    {
        echo "not reached\n";

        return PSFS_PASS_ON;
    }
}

stream_filter_register('closer', 'Closer');

foreach (['stream_filter_append', 'stream_filter_prepend'] as $add) {
    foreach (['pipe', 'socket'] as $type) {
        $child = [getenv('TEST_PHP_EXECUTABLE'), '-n', '-r', 'exit(stream_get_contents(STDIN) === "" ? 7 : 8);'];
        $process = proc_open($child, [0 => $type === 'pipe' ? ['pipe', 'r'] : ['socket']], $pipes);
        $filter = $add($pipes[0], 'closer', STREAM_FILTER_WRITE, $process);
        echo "$add, $type: " . var_export($filter, true) . "\n";
        echo "handle: " . get_resource_type($pipes[0]) . "\n";
    }
}

?>
--EXPECT--
proc_close: 7
stream_filter_append, pipe: false
handle: Unknown
proc_close: 7
stream_filter_append, socket: false
handle: Unknown
proc_close: 7
stream_filter_prepend, pipe: false
handle: Unknown
proc_close: 7
stream_filter_prepend, socket: false
handle: Unknown
