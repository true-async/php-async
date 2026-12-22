--TEST--
Output Buffer: set_exception_handler() gets the exception of the last callback of the main script
--FILE--
<?php

use function Async\delay;

/* Each case ends a script of its own. */
if (!isset($argv[1])) {
    foreach (['handled', 'rethrown'] as $case) {
        $process = proc_open([PHP_BINARY, '-n', __FILE__, $case], [1 => ['pipe', 'w']], $pipes);
        $output = strtok(stream_get_contents($pipes[1]), ':');
        echo "$case: $output, exit code: ", proc_close($process), "\n";
    }

    exit;
}

set_exception_handler(function (Throwable $e) use ($argv) {
    delay(1);
    echo ", handler gets \"{$e->getMessage()}\"";

    if ($argv[1] === 'rethrown') {
        throw $e;
    }
});

ob_start(function ($buffer) {
    delay(1);

    throw new Exception('from the callback');
});

delay(1);
echo 'body';

?>
--EXPECT--
handled: body, handler gets "from the callback", exit code: 0
rethrown: body, handler gets "from the callback"
Fatal error, exit code: 255
