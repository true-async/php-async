--TEST--
Timeout, Future and Thread cannot be unserialized into an object without an event
--FILE--
<?php

foreach (['Async\Timeout', 'Async\Future', 'Async\Thread'] as $class) {
    try {
        Async\await(unserialize('O:' . strlen($class) . ":\"$class\":0:{}"));
        echo "not reached\n";
    } catch (Exception $e) {
        echo $e->getMessage(), "\n";
    }
}
?>
--EXPECT--
Unserialization of 'Async\Timeout' is not allowed
Unserialization of 'Async\Future' is not allowed
Unserialization of 'Async\Thread' is not allowed
