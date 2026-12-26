--TEST--
Function observers: a fatal error cuts a coroutine that is deep in its calls
--EXTENSIONS--
zend_test
--INI--
zend_test.observer.enabled=1
zend_test.observer.show_output=1
zend_test.observer.observe_function_names=deep
--FILE--
<?php

use function Async\delay;
use function Async\spawn;

$waiting = 0;

function deep(int $level, int $a = 1, int $b = 2, int $c = 3): int {
    if ($level === 0) {
        $GLOBALS['waiting']++;
        delay(10000);
    }

    return deep($level - 1) + 1;
}

/* More calls than the first page of the VM stack has room for, and fewer */
spawn(deep(...), 100);
spawn(deep(...), 50);
/* The time of one delay() can be over before the coroutines had their turn */
while ($waiting < 2) {
    delay(1);
}

eval('class Duplicate {} class Duplicate {}');

?>
--EXPECTF--
%A
<deep>
%A
Fatal error: Cannot redeclare class Duplicate %s
%A
</deep>
