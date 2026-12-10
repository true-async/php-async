--TEST--
A child process does not inherit the reactor's copy of stdout: the parent's reader gets EOF when PHP exits
--SKIPIF--
<?php
if (PHP_OS_FAMILY === 'Windows') echo "skip Unix-only test";
if (getenv('TEST_PHP_EXECUTABLE') === false) echo "skip no php executable defined";
?>
--FILE--
<?php

// The inner PHP writes to its stdout, starts a child with its own stdio and exits at once.
$inner = <<<'PHP'
echo "inner writes\n";
$null = ['file', '/dev/null', 'w'];
proc_open(['sleep', '2'], [0 => ['file', '/dev/null', 'r'], 1 => $null, 2 => $null], $pipes);
PHP;

$start = hrtime(true);
$process = proc_open(
    [getenv('TEST_PHP_EXECUTABLE'), '-r', $inner],
    [0 => ['file', '/dev/null', 'r'], 1 => ['pipe', 'w'], 2 => ['file', '/dev/null', 'w']],
    $pipes,
);

echo stream_get_contents($pipes[1]);
$ms = intdiv(hrtime(true) - $start, 1000000);
echo $ms < 1000 ? "EOF when the inner PHP exits\n" : "EOF after {$ms} ms\n";

fclose($pipes[1]);
proc_close($process);
?>
--EXPECT--
inner writes
EOF when the inner PHP exits
