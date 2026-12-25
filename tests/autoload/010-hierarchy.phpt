--TEST--
Autoload: a class whose parent, interface, trait or types are loaded by an autoloader that waits
--FILE--
<?php

use function Async\spawn;

require __DIR__ . '/wait_until_blocked.inc';

$classes = [
    'Parents' => 'class Parents extends ParentOfIt implements InterfaceOfIt { use TraitOfIt; }',
    'ParentOfIt' => 'class ParentOfIt { }',
    'InterfaceOfIt' => 'interface InterfaceOfIt { }',
    'TraitOfIt' => 'trait TraitOfIt { }',
    // A type that is checked after the class is in the table.
    'Base' => 'class Base { function get(): Wide { } }',
    'Wide' => 'class Wide { }',
    'Types' => 'class Types extends Base { function get(): Narrow { return new Narrow(); } }',
    'Narrow' => 'class Narrow extends Wide { }',
    'ChildOfTypes' => 'class ChildOfTypes extends Types { }',
    // The type extends the class that declares it.
    'Tree' => 'class Tree { function root(): Tree { return $this; } }',
    'Branch' => 'class Branch extends Tree { function root(): Leaf { return new Leaf(); } }',
    'Leaf' => 'class Leaf extends Branch { }',
];
$second = null;

spl_autoload_register(static function (string $class) use ($classes, &$second): void {
    Async\suspend();
    wait_until_blocked($second);
    eval($classes[$class]);
});

foreach ([
    ['Parents', 'Parents'],
    ['Types', 'ChildOfTypes'],
    ['Branch', 'Leaf'],
] as [$one, $other]) {
    $second = null;
    $first = spawn(static fn(): string => get_class(new $one()));
    $second = spawn(static fn(): string => get_class(new $other()));
    echo outcome($first), ', ', outcome($second), "\n";
}

echo get_class((new ChildOfTypes())->get()), ' ', get_class((new Branch())->root()), "\n";
echo implode(' ', class_implements('Parents')), ' ', implode(' ', class_uses('Parents')), "\n";

?>
--EXPECT--
'Parents', 'Parents'
'Types', 'ChildOfTypes'
'Branch', 'Leaf'
Narrow Leaf
InterfaceOfIt TraitOfIt
