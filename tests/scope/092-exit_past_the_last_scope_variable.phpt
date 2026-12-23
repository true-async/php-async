--TEST--
Scope: exit() in the function holding the last reference to a Scope ends the script, finally() handlers run
--FILE--
<?php

use Async\Scope;
use function Async\delay;

function job(): void
{
    $parent = new Scope();
    $parent->finally(static function (): void {
        echo "finally of the parent\n";
    });
    $child = Scope::inherit($parent);
    $child->finally(static function (): void {
        delay(20);
        echo "finally of the child\n";
    });

    exit("exit\n");
}

job();
echo "must not run\n";
?>
--EXPECT--
exit
finally of the parent
finally of the child
