--TEST--
Another coroutine may change or copy the $output variable while exec() runs
--SKIPIF--
<?php
if (PHP_OS_FAMILY === "Windows") echo "skip POSIX shell required";
?>
--FILE--
<?php

use function Async\spawn;
use function Async\await;
use function Async\delay;

class Noisy
{
    public function __destruct()
    {
        echo "destroyed\n";
    }
}

$changes = [
    'nothing' => function (&$output) {},
    'copy' => function (&$output) use (&$copy) { $copy = $output; },
    'integer' => function (&$output) { $output = 5; },
    'string' => function (&$output) { $output = str_repeat('z', 5); },
    'object' => function (&$output) { $output = new Noisy(); },
    'array' => function (&$output) { $output = ['key' => 'other']; },
    'unset' => function (&$output) { unset($output); },
];

foreach ($changes as $name => $change) {
    $output = ['before'];
    $command = spawn(function () use (&$output) {
        return exec('echo one; sleep 0.1; echo two; printf three', $output, $code);
    });
    delay(40);
    $change($output);
    $last = await($command);
    echo "$name: $last ", json_encode($output), "\n";
}
echo 'the copy: ', json_encode($copy), "\n";

$output = ['before'];
$command = spawn(function () use (&$output) {
    exec('echo one; sleep 5', $output);
});
delay(100);
$command->cancel();
try {
    await($command);
} catch (Async\AsyncCancellation) {
    echo 'cancelled: ', json_encode($output), "\n";
}

$output = [PHP_INT_MAX => 'last'];
echo 'no index left: ', exec('echo one', $output), ' ', count($output), "\n";
?>
--EXPECT--
nothing: three ["before","one","two","three"]
copy: three ["before","one","two","three"]
integer: three ["one","two","three"]
string: three ["one","two","three"]
destroyed
object: three ["one","two","three"]
array: three {"key":"other","0":"one","1":"two","2":"three"}
unset: three ["before","one","two","three"]
the copy: ["before"]
cancelled: ["before","one"]
no index left: one 1
