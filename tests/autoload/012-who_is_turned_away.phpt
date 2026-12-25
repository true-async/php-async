--TEST--
Autoload: in a cycle the lookup that can do without the class is turned away
--FILE--
<?php

use function Async\spawn;
use function Async\suspend;

require __DIR__ . '/wait_until_blocked.inc';

$classes = [
    'Tree' => 'class Tree { function root(): Tree { return $this; } }',
    // It is in the class table and waits for its type, which extends it.
    'Branch' => 'class Branch extends Tree { function root(): Leaf { return new Leaf(); } }',
    'Leaf' => 'class Leaf extends Branch { }',
    'Child' => 'class Child extends Base { }',
    // It only asks whether there is a Child.
    'Base' => 'if (!class_exists("Child")) { class Base { } }',
];
$second = null;

spl_autoload_register(static function (string $class) use ($classes, &$second): void {
    // Until the second one has declared its class and waits for this one.
    if ($class === 'Leaf' || $class === 'Base') {
        while ($second === null) {
            suspend();
        }

        wait_until_blocked($second);
    }

    eval($classes[$class]);
});

foreach ([['Leaf', 'Branch'], ['Base', 'Child']] as [$one, $other]) {
    $second = null;
    $first = spawn(static fn(): string => get_class(new $one()));
    $second = spawn(static fn(): string => get_class(new $other()));
    echo outcome($first), ', ', outcome($second), "\n";
}

echo get_class((new Branch())->root()), ' ', get_parent_class('Child'), "\n";

?>
--EXPECT--
'Leaf', 'Branch'
'Base', 'Child'
Leaf Base
