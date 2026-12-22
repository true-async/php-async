--TEST--
Dropping a process handle does not wait for its child while the close flush of proc_close() starts the scheduler
--SKIPIF--
<?php
if (!function_exists("proc_open")) echo "skip proc_open() is not available";
if (getenv('TEST_PHP_EXECUTABLE') === false) echo "skip no php executable defined";
?>
--FILE--
<?php

use function Async\spawn;
use function Async\await;

class Dropper extends php_user_filter
{
    public function filter($in, $out, &$consumed, bool $closing): int
    {
        if ($closing) {
            await(spawn(function () {
                $start = hrtime(true);
                $GLOBALS['dropped'] = null;
                $seconds = (hrtime(true) - $start) / 1e9;
                echo $seconds < 2 ? "handle dropped at once\n" : "handle dropped in $seconds s\n";
            }));
        }

        return PSFS_PASS_ON;
    }
}

stream_filter_register('dropper', 'Dropper');

$php = getenv('TEST_PHP_EXECUTABLE');
$dropped = proc_open([$php, '-n', '-r', 'sleep(4);'], [], $unused);
$process = proc_open([$php, '-n', '-r', 'stream_get_contents(STDIN);'], [0 => ['pipe', 'r']], $pipes);
$pipe = $pipes[0];
stream_filter_append($pipe, 'dropper', STREAM_FILTER_WRITE);

echo "close: " . proc_close($process) . "\n";

?>
--EXPECT--
handle dropped at once
close: 0
