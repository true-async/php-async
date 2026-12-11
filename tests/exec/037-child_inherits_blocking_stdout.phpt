--TEST--
A child that writes much to PHP's stdout pipe gets a blocking stdout, not EAGAIN
--SKIPIF--
<?php
if (PHP_OS_FAMILY === 'Windows') echo "skip Unix-only test";
if (getenv('TEST_PHP_EXECUTABLE') === false) echo "skip no php executable defined";
?>
--FILE--
<?php

// The inner PHP writes to its stdout first, so the reactor owns it, then a child fills the pipe.
$inner = <<<'PHP'
echo "parent\n";
proc_close(proc_open(['sh', '-c', 'head -c 300000 /dev/zero | tr "\0" a'], [], $pipes));
PHP;

$process = proc_open(
    [getenv('TEST_PHP_EXECUTABLE'), '-r', $inner],
    [0 => ['file', '/dev/null', 'r'], 1 => ['pipe', 'w'], 2 => ['pipe', 'w']],
    $pipes,
);

usleep(500_000); // a slow reader: the pipe fills while the child writes
echo "bytes: ", strlen(stream_get_contents($pipes[1])), "\n";
echo "stderr: ", stream_get_contents($pipes[2]), "\n";
proc_close($process);
?>
--EXPECT--
bytes: 300007
stderr: 
