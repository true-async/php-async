--TEST--
Output Buffer: a callback starts the scheduler when no coroutine is left
--FILE--
<?php

use function Async\await;
use function Async\delay;
use function Async\spawn;

/* The script itself never uses the scheduler, or its buffer is opened by a
 * shutdown function. Each case ends a script of its own. */
$callback = fn($buffer) => "<$buffer " . await(spawn(function () {
    delay(1);

    return 'child';
})) . ">\n";

switch ($argv[1] ?? null) {
    case null:
        foreach (['script', 'shutdown function'] as $case) {
            $process = proc_open([PHP_BINARY, '-n', __FILE__, $case], [1 => ['pipe', 'w']], $pipes);
            echo "$case: ", stream_get_contents($pipes[1]), "exit code: ", proc_close($process), "\n";
        }
        break;

    case 'script':
        ob_start($callback);
        echo 'body';
        break;

    case 'shutdown function':
        delay(1);
        register_shutdown_function(function () use ($callback) {
            ob_start($callback);
            echo 'body';
        });
}

?>
--EXPECT--
script: <body child>
exit code: 0
shutdown function: <body child>
exit code: 0
