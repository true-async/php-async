--TEST--
proc_open() with a 'file' spec on php://stdout works when stdout is a pipe
--SKIPIF--
<?php
if (PHP_OS_FAMILY === 'Windows') echo "skip Unix-only test";
if (getenv('TEST_PHP_EXECUTABLE') === false) echo "skip no php executable defined";
?>
--FILE--
<?php

$inner = <<<'PHP'
$process = proc_open(['echo', 'child'], [1 => ['file', 'php://stdout', 'w']], $pipes);
$started = $process !== false;
$status = $started ? proc_close($process) : null;
var_dump($started, $status);
echo "inner still writes\n";
PHP;

$process = proc_open(
    [getenv('TEST_PHP_EXECUTABLE'), '-r', $inner],
    [0 => ['file', '/dev/null', 'r'], 1 => ['pipe', 'w'], 2 => ['pipe', 'w']],
    $pipes,
);

echo stream_get_contents($pipes[1]);
echo stream_get_contents($pipes[2]);
fclose($pipes[1]);
fclose($pipes[2]);
proc_close($process);
?>
--EXPECT--
child
bool(true)
int(0)
inner still writes
