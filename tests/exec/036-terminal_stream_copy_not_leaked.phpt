--TEST--
A stream on a terminal leaks no descriptor when opened, closed and handed to proc_open()
--SKIPIF--
<?php
if (PHP_OS_FAMILY !== 'Linux') echo "skip Linux-only test: counts /proc/self/fd";
if (getenv('TEST_PHP_EXECUTABLE') === false) echo "skip no php executable defined";
$p = @proc_open(['true'], [0 => ['pty']], $pipes);
if ($p === false) echo "skip pty descriptors are not supported";
?>
--FILE--
<?php

$inner = <<<'PHP'
$count = fn () => count(scandir('/proc/self/fd'));
$round = function () {
    fclose(fopen('php://stdout', 'w'));
    proc_close(proc_open(['true'], [1 => ['file', 'php://stdout', 'w']], $pipes));
};
$round();
$before = $count();
for ($i = 0; $i < 10; $i++) {
    $round();
}
file_put_contents(getenv('REPORT'), (posix_isatty(STDOUT) ? 'terminal' : 'not a terminal') . ', leaked ' . ($count() - $before));
PHP;

$report = tempnam(sys_get_temp_dir(), 'report');
$process = proc_open(
    [getenv('TEST_PHP_EXECUTABLE'), '-r', $inner],
    [0 => ['pty'], 1 => ['pty'], 2 => ['pty']],
    $pipes,
    null,
    ['REPORT' => $report] + getenv(),
);
// The inner script writes nothing to the terminal; reading the master would end in EIO.
while (proc_get_status($process)['running']) {
    usleep(10_000);
}
proc_close($process);
echo file_get_contents($report), "\n";
unlink($report);
?>
--EXPECT--
terminal, leaked 0
