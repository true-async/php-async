--TEST--
Pool: the script ends after stream_select() on a process pipe with a healthcheck pool open
--SKIPIF--
<?php
if (PHP_OS_FAMILY === 'Windows') echo "skip stream_select() on a pipe has no reactor event on Windows";
?>
--FILE--
<?php

use Async\Pool;

$pool = new Pool(
    factory: fn () => new stdClass(),
    healthcheck: fn (object $r): bool => true,
    max: 1,
    healthcheckInterval: 100,
);

$process = proc_open(
    [PHP_BINARY, '-r', 'fgets(STDIN);'],
    [0 => ['pipe', 'r'], 1 => ['pipe', 'w']],
    $pipes,
);

$read = [$pipes[1]];
$write = $except = null;
echo "ready: ", stream_select($read, $write, $except, 0, 10000), "\n";

register_shutdown_function(function () use ($pipes, $process) {
    fclose($pipes[0]);
    fclose($pipes[1]);
    proc_close($process);
    print("process ends\n");
});
echo "main ends\n";
?>
--EXPECT--
ready: 0
main ends
process ends
