--TEST--
After PHP exits, the next program writing to the same stdout pipe finds it blocking
--SKIPIF--
<?php
if (PHP_OS_FAMILY === 'Windows') echo "skip Unix-only test";
if (getenv('TEST_PHP_EXECUTABLE') === false) echo "skip no php executable defined";
?>
--FILE--
<?php

$php = escapeshellarg(getenv('TEST_PHP_EXECUTABLE'));
$process = proc_open(
    ['sh', '-c', "$php -r 'echo \"x\";'; head -c 300000 /dev/zero | tr '\\0' a"],
    [0 => ['file', '/dev/null', 'r'], 1 => ['pipe', 'w'], 2 => ['pipe', 'w']],
    $pipes,
);

usleep(500_000);
echo "bytes: ", strlen(stream_get_contents($pipes[1])), "\n";
echo "stderr: ", stream_get_contents($pipes[2]), "\n";
proc_close($process);
?>
--EXPECT--
bytes: 300001
stderr: 
