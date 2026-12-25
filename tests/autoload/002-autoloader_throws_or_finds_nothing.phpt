--TEST--
Autoload: whoever waited for an autoloader that threw or found nothing calls it again
--FILE--
<?php

use function Async\spawn;

require __DIR__ . '/wait_until_blocked.inc';

$others = [];
$calls = 0;

spl_autoload_register(static function (string $class) use (&$others, &$calls): void {
    $call = ++$calls;

    if ($call === 1) {
        wait_until_blocked(...$others);
    }

    echo "autoload $class, call $call\n";

    if ($class === 'Missing') {
        return;
    }

    if ($call < 3) {
        throw new LogicException("call $call");
    }

    eval("class $class { }");
});

function three(Closure $need): void
{
    global $others, $calls;
    $calls = 0;
    $first = spawn($need);
    $others = [spawn($need), spawn($need)];

    foreach ([$first, ...$others] as $coroutine) {
        echo outcome($coroutine), "\n";
    }
}

three(static fn(): string => get_class(new Payment()));
three(static fn(): string => get_class(new Missing()));

?>
--EXPECT--
autoload Payment, call 1
autoload Payment, call 2
autoload Payment, call 3
LogicException: call 1
LogicException: call 2
'Payment'
autoload Missing, call 1
autoload Missing, call 2
autoload Missing, call 3
Error: Class "Missing" not found
Error: Class "Missing" not found
Error: Class "Missing" not found
