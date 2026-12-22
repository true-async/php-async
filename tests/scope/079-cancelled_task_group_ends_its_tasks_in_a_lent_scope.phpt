--TEST--
The running tasks of a cancelled or disposed TaskGroup do not keep the process alive in a lent scope either
--FILE--
<?php

use Async\Scope;
use Async\TaskGroup;
use function Async\delay;
use function Async\suspend;

$start = hrtime(true);
$cancelled = [];

foreach (['cancel', 'dispose'] as $method) {
    $started = false;
    $group = new TaskGroup(2, null, (new Scope())->allowZombies());
    $group->spawn(function () use ($method, &$started, &$cancelled) {
        $started = true;

        try {
            delay(10000);
            echo $method, ": slept\n";
        } catch (\Async\AsyncCancellation $e) {
            $cancelled[] = $method;
        }
    });

    while (!$started) {
        suspend();
    }

    unset($started);
    $group->$method();
}

register_shutdown_function(function () use ($start, &$cancelled) {
    sort($cancelled);
    echo implode(", ", $cancelled), "\n";
    echo "in time: ", (hrtime(true) - $start) / 1e9 < 5 ? "yes" : "no", "\n";
});

echo "main ends\n";
?>
--EXPECT--
main ends
cancel, dispose
in time: yes
