--TEST--
A timeout of another coroutine that is due when exec() suspends does not share its $output array
--SKIPIF--
<?php
if (PHP_OS_FAMILY === "Windows") echo "skip POSIX shell required";
?>
--INI--
zend.exception_ignore_args=0
--FILE--
<?php

use function Async\spawn;
use function Async\await;
use function Async\delay;
use function Async\timeout;

$kept = null;
$waiter = spawn(function () use (&$kept) {
    try {
        await(spawn(fn () => delay(3000)), timeout(20));
    } catch (Async\AsyncCancellation $exception) {
        $kept = $exception;
    }
});
$command = spawn(function () {
    // The timeout is due when exec() suspends, and its backtrace holds the arguments of exec().
    // Only a coroutine that ran for more than 100 ms enters the event loop itself.
    for ($end = hrtime(true) + 150_000_000; hrtime(true) < $end;);
    exec('echo one; echo two', $output, $code);
    return $output;
});
echo json_encode(await($command)), "\n";

for ($exception = $kept; $exception !== null; $exception = $exception->getPrevious()) {
    foreach ($exception->getTrace() as $frame) {
        if ($frame['function'] === 'exec') {
            $arguments[] = $frame['args'][1];
        }
    }
}
echo 'in the backtrace: ', json_encode(array_unique($arguments, SORT_REGULAR)), "\n";
exit(0);
?>
--EXPECT--
["one","two"]
in the backtrace: [[]]
