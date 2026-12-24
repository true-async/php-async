--TEST--
Future and FutureState cannot be cloned
--FILE--
<?php

$state = new Async\FutureState();
$state->ignore();

foreach ([$state, (new Async\Future($state))->ignore()] as $object) {
    try {
        clone $object;
    } catch (Error $e) {
        echo $e->getMessage(), "\n";
    }
}

?>
--EXPECT--
Trying to clone an uncloneable object of class Async\FutureState
Trying to clone an uncloneable object of class Async\Future
