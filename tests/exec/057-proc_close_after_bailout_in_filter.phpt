--TEST--
proc_close() in a shutdown function after a fatal error in a write filter of the child's stdin
--SKIPIF--
<?php
if (!function_exists("proc_open")) echo "skip proc_open() is not available";
if (getenv('TEST_PHP_EXECUTABLE') === false) echo "skip no php executable defined";
?>
--FILE--
<?php

/* The interrupted write is over: proc_close() finishes the stream at once and
 * does not leave its onClose() to the end of the request. */
class Broken extends php_user_filter
{
    public function filter($in, $out, &$consumed, bool $closing): int
    {
        if (!$closing) {
            eval('class Broken {}');
        }

        return PSFS_PASS_ON;
    }

    public function onClose(): void
    {
        echo "onClose\n";
    }
}

stream_filter_register('broken', 'Broken');

$child = [getenv('TEST_PHP_EXECUTABLE'), '-n', '-r', 'exit(stream_get_contents(STDIN) === "" ? 7 : 8);'];
$process = proc_open($child, [0 => ['pipe', 'r']], $pipes);
stream_filter_append($pipes[0], 'broken', STREAM_FILTER_WRITE);

register_shutdown_function(function () use ($process) {
    echo "\n";
    echo "proc_close: " . proc_close($process) . "\n";
});

fwrite($pipes[0], 'hello');

?>
--EXPECTF--
Fatal error: Cannot redeclare class Broken (previously declared in %s:%d) in %s on line %d

onClose
proc_close: 7
