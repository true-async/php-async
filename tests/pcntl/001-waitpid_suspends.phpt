--TEST--
pcntl_waitpid() suspends only its coroutine
--SKIPIF--
<?php
if (!function_exists("pcntl_waitpid")) echo "skip pcntl required";
?>
--FILE--
<?php

require __DIR__ . '/common.inc';

[$process, $pid] = start_child(['sh', '-c', 'sleep 0.3; exit 7']);

[$result, $ticks] = ticks_during(function () use ($pid) {
    $result = pcntl_waitpid($pid, $status, 0, $rusage);
    return [$result === $pid, pcntl_wexitstatus($status), isset($rusage['ru_utime.tv_sec'])];
});

var_dump($result);
echo $ticks >= 5 ? "others ran\n" : "others stood still: $ticks\n";
?>
--EXPECT--
array(3) {
  [0]=>
  bool(true)
  [1]=>
  int(7)
  [2]=>
  bool(true)
}
others ran
