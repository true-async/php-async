--TEST--
Autoload: a warning has its own line while another coroutine waits for a class inside a constant expression
--FILE--
<?php

use function Async\await;
use function Async\spawn;
use function Async\suspend;

require __DIR__ . '/wait_until_blocked.inc';

class Constants
{
    const VALUE = Linked::VALUE;
}

$open = false;

spl_autoload_register(static function (string $class) use (&$open): void {
    while (!$open) {
        suspend();
    }

    eval("class $class { }");
});

function declare_linked(): void
{
    // Not through the autoloader: the class is declared and waits for its parent.
    class Linked extends ParentOfLinked { const VALUE = 1; }
}

$first = spawn(declare_linked(...));

while (!$first->isStarted()) {
    suspend();
}

$second = spawn(static fn(): int => Constants::VALUE);
wait_until_blocked($second);
echo $undefined; $line = __LINE__;
echo "expected: line $line\n";

$open = true;
await($first);
echo outcome($second), "\n";

?>
--EXPECTREGEX--
Warning: Undefined variable \$undefined in \S+ on line (\d+)
expected: line \1
1
