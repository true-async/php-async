--TEST--
Output Buffer: a callback of the main script suspends when the buffer is flushed at the end of the script
--FILE--
<?php

use function Async\await;
use function Async\delay;
use function Async\spawn;

/* Each case ends a script of its own. */
$cases = [
    'read' => function () {
        $file = fopen(__FILE__, 'r');

        return trim(fgets($file));
    },
    'delay' => function () {
        delay(1);

        return 'delayed';
    },
    'await' => fn() => await(spawn(fn() => 'child')),
];

$ends = [
    'return' => fn() => null,
    'exit' => fn() => exit(3),
    'throw' => fn() => throw new Exception('from the script'),
];

if (!isset($argv[1])) {
    foreach ($cases as $case => $_) {
        foreach ($ends as $end => $_) {
            $args = [PHP_BINARY, '-n', '-d', 'display_errors=0', '-d', 'log_errors=0', __FILE__, $case, $end];
            $process = proc_open($args, [1 => ['pipe', 'w']], $pipes);
            $output = trim(stream_get_contents($pipes[1]));
            echo "$case, $end: $output ", proc_close($process), "\n";
        }
    }

    exit;
}

ob_start(fn($buffer) => "[$buffer " . $cases[$argv[1]]() . "]\n");
delay(1);
echo 'body';
$ends[$argv[2]]();

?>
--EXPECT--
read, return: [body <?php] 0
read, exit: [body <?php] 3
read, throw: [body <?php] 255
delay, return: [body delayed] 0
delay, exit: [body delayed] 3
delay, throw: [body delayed] 255
await, return: [body child] 0
await, exit: [body child] 3
await, throw: [body child] 255
