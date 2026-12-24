--TEST--
Autoload: cancellation of the coroutine that waits for an autoloader, and of the one that called it
--FILE--
<?php

use function Async\spawn;

require __DIR__ . '/wait_until_blocked.inc';

$open = false;
$calls = 0;

spl_autoload_register(static function (string $class) use (&$open, &$calls): void {
    $calls++;

    while (!$open) {
        Async\delay(1);
    }

    eval("class $class { }");
});

function three(string $class, int $cancelled): void
{
    global $open, $calls;
    $open = false;
    $calls = 0;
    $coroutines = [];

    for ($i = 0; $i < 3; $i++) {
        $coroutines[] = $coroutine = spawn(static fn(): bool => class_exists($class));
        wait_until_blocked($coroutine);
    }

    $coroutines[$cancelled]->cancel(new Async\AsyncCancellation('enough'));
    echo outcome($coroutines[$cancelled]), "\n";
    $open = true;

    foreach ($coroutines as $i => $coroutine) {
        if ($i !== $cancelled) {
            echo outcome($coroutine), ' ';
        }
    }

    echo "calls: $calls\n";
}

three('WaiterCancelled', 1);
three('LoaderCancelled', 0);

?>
--EXPECT--
Async\AsyncCancellation: enough
true true calls: 1
Async\AsyncCancellation: enough
true true calls: 2
