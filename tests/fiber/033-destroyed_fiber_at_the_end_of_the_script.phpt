--TEST--
Fiber: the end of the script does not run the catch blocks of a destroyed fiber
--FILE--
<?php

$cases = [
    'the script ends' => static fn() => null,
    'exit()' => static fn() => exit(0),
    'an exception' => static fn() => throw new Exception('uncaught'),
];

if (isset($argv[1])) {
    $fiber = new Fiber(static function (): void {
        try {
            Fiber::suspend();
        } catch (Throwable $exception) {
            echo 'caught ', get_class($exception), ', ';
        } finally {
            echo 'finally, ';
        }

        echo 'the fiber goes on, ';
    });
    $fiber->start();
    unset($fiber);
    set_exception_handler(static function (Throwable $exception): void { echo $exception->getMessage(), ', '; });
    $cases[$argv[1]]();
    return;
}

foreach (array_keys($cases) as $name) {
    $command = escapeshellarg(PHP_BINARY) . ' ' . getenv('TEST_PHP_EXTRA_ARGS') . ' '
        . escapeshellarg(__FILE__) . ' ' . escapeshellarg($name);
    echo "$name: ", shell_exec($command), "\n";
}

?>
--EXPECT--
the script ends: finally, 
exit(): finally, 
an exception: uncaught, finally, 
