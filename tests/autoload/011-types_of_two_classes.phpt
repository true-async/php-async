--TEST--
Autoload: two coroutines link classes at once, and each waits for the types of its own
--FILE--
<?php

use function Async\spawn;
use function Async\suspend;

require __DIR__ . '/wait_until_blocked.inc';

$classes = [
    'Wide' => 'class Wide { }',
    'Base1' => 'class Base1 { function a(): Wide { } function b(): Wide { } }',
    'Base2' => 'class Base2 { function c(): Wide { } }',
    'Child1' => 'class Child1 extends Base1 { function a(): A { } function b(): B { } }',
    'Child2' => 'class Child2 extends Base2 { function c(): C { } }',
    'A' => 'class A extends Wide { }',
    'B' => 'class B extends Wide { }',
    'C' => 'class C extends Wide { }',
];
$first = null;
$second = null;
$second_loads_b = false;

spl_autoload_register(static function (string $class) use ($classes, &$first, &$second, &$second_loads_b): void {
    if ($class === 'A') {
        // Until the second one is linking its class as well.
        while (!$second_loads_b && !class_exists('C', false) && !$second->isCompleted()) {
            suspend();
        }
    } elseif ($class === 'B' && Async\current_coroutine() === $second) {
        // It has taken a type of the first one, which goes on without it.
        $second_loads_b = true;

        while (!$first->isCompleted()) {
            suspend();
        }
    }

    eval($classes[$class]);
});

$first = spawn(static fn(): string => get_class(new Child1()));
$second = spawn(static fn(): string => get_class(new Child2()));
echo outcome($first), ', ', outcome($second), "\n";

?>
--EXPECT--
'Child1', 'Child2'
