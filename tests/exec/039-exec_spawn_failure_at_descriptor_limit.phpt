--TEST--
exec() that cannot spawn because descriptors are exhausted fails with a warning, without heap corruption
--SKIPIF--
<?php
if (PHP_OS_FAMILY === 'Windows') echo "skip Unix-only test";
if (!function_exists('posix_setrlimit')) echo "skip posix_setrlimit() is not available";
?>
--EXTENSIONS--
posix
--FILE--
<?php

posix_setrlimit(POSIX_RLIMIT_NOFILE, 64, 64);

$kept = [];
while (count($kept) < 1000 && ($file = @fopen('/dev/null', 'r')) !== false) {
    $kept[] = $file;
}
array_pop($kept); // one descriptor free: too few for the spawn's pipes

$output = [];
$status = null;
$result = exec('echo child', $output, $status);
var_dump($result, $status);

$kept = [];
echo exec('echo again'), "\n";
?>
--EXPECTF--
Warning: exec(): Failed to spawn process: too many open files in %s on line %d
bool(false)
int(-1)
again
