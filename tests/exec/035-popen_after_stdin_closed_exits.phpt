--TEST--
A script that closed STDIN and leaves a popen() write pipe open exits
--SKIPIF--
<?php
if (PHP_OS_FAMILY === 'Windows') echo "skip Unix-only test";
if (getenv('TEST_PHP_EXECUTABLE') === false) echo "skip no php executable defined";
?>
--FILE--
<?php

// With descriptor 0 free, the reactor's copy of the popen() descriptor must not land on it.
$inner = <<<'PHP'
fclose(STDIN);
$pipe = popen('cat > /dev/null', 'w');
fwrite($pipe, "data\n");
echo "inner ends\n";
PHP;

$process = proc_open(
    [getenv('TEST_PHP_EXECUTABLE'), '-r', $inner],
    [0 => ['file', '/dev/null', 'r'], 1 => ['pipe', 'w'], 2 => ['file', '/dev/null', 'w']],
    $pipes,
);

$start = hrtime(true);
while (proc_get_status($process)['running'] && hrtime(true) - $start < 3_000_000_000) {
    usleep(10_000);
}

$running = proc_get_status($process)['running'];
if ($running) {
    proc_terminate($process, 9);
}
echo stream_get_contents($pipes[1]);
echo $running ? "inner hangs\n" : "inner exits\n";
fclose($pipes[1]);
proc_close($process);
?>
--EXPECT--
inner ends
inner exits
