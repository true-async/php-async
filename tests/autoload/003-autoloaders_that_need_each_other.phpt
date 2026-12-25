--TEST--
Autoload: coroutines whose autoloaders need each other's class do not wait for ever
--FILE--
<?php

use function Async\await;
use function Async\spawn;
use function Async\suspend;

require __DIR__ . '/wait_until_blocked.inc';

// The event loop stays alive: a cycle must be seen without a deadlock of the whole script.
$over = false;
$alive = spawn(static function () use (&$over): void {
    while (!$over) {
        Async\delay(1);
    }
});

$running = [];
$needs = ['A1' => 'A1', 'B1' => 'B2', 'B2' => 'B1', 'C1' => 'C2', 'C2' => 'C3', 'C3' => 'C1'];

spl_autoload_register(static function (string $class) use (&$running, $needs): void {
    $running[$class] = true;

    // All of the cycle are being loaded.
    foreach (array_keys($needs) as $other) {
        while ($other[0] === $class[0] && !isset($running[$other])) {
            suspend();
        }
    }

    $found[$class] = class_exists($needs[$class]);
    eval("class $class { }");
    $running[$class] = $found[$class];
});

foreach (['A', 'B', 'C'] as $cycle) {
    $coroutines = [];

    foreach (array_keys($needs) as $class) {
        if ($class[0] === $cycle) {
            $coroutines[] = spawn(static fn(): bool => class_exists($class));
        }
    }

    foreach ($coroutines as $coroutine) {
        echo outcome($coroutine), ' ';
    }

    $turned_away = array_filter($running, static fn(bool $found, string $class): bool => $class[0] === $cycle && !$found, ARRAY_FILTER_USE_BOTH);
    echo 'turned away: ', count($turned_away), "\n";
}

$over = true;
await($alive);

?>
--EXPECT--
true turned away: 1
true true turned away: 1
true true true turned away: 1
