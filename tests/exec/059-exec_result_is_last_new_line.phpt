--TEST--
exec() returns the last line of its own output, not what the $output array held before
--SKIPIF--
<?php
if (PHP_OS_FAMILY === "Windows") echo "skip POSIX shell required";
?>
--FILE--
<?php

use function Async\spawn;
use function Async\await;

await(spawn(function () {
    $output = ['earlier'];
    var_dump(exec('true', $output));

    $output = ['name' => 'earlier', 7 => 'seven'];
    var_dump(exec('echo one; echo two', $output));
    echo json_encode($output), "\n";

    $output = [new stdClass];
    var_dump(exec('true', $output));
}));
?>
--EXPECT--
string(0) ""
string(3) "two"
{"name":"earlier","7":"seven","8":"one","9":"two"}
string(0) ""
