--TEST--
Future: a second call of the constructor is refused
--FILE--
<?php

use Async\Future;
use Async\FutureState;

$state = new FutureState();
$future = new Future($state);
$other = new FutureState();
$other->ignore();

try {
    $future->__construct($other);
} catch (Async\AsyncException $e) {
    echo $e->getMessage(), "\n";
}

$state->complete('first');
echo $future->await(), "\n";

?>
--EXPECT--
Future is already constructed
first
