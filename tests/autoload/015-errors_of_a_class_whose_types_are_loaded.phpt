--TEST--
Autoloading: what a class reports is not lost when the autoloader for its types links another class
--FILE--
<?php

use function Async\await;
use function Async\spawn;
use function Async\suspend;

set_error_handler(static function (int $level, string $message): bool {
    echo strstr($message, '()', true), "\n";
    return true;
});

spl_autoload_register(static function (string $class) {
    suspend();
    $n = substr($class, -1);

    if ($class === "Type$n") {
        eval("class Type$n extends BaseType$n implements Countable { function count() { return 1; } }");
    } else {
        eval("class $class {}");
    }

    suspend();
});

$declare = static function (int $n): string {
    eval(<<<PHP
        class Parent$n { function m(): BaseType$n { return new BaseType$n; } }
        class Child$n extends Parent$n implements IteratorAggregate {
            function getIterator() {}
            function m(): Type$n { return new Type$n; }
        }
        PHP);

    return get_class((new ("Child$n"))->m());
};

echo $declare(1), "\n--\n";

$coroutines = [spawn($declare, 2), spawn($declare, 3)];

foreach ($coroutines as $coroutine) {
    echo await($coroutine), "\n";
}

?>
--EXPECT--
Return type of Type1::count
Return type of Child1::getIterator
Type1
--
Return type of Type2::count
Return type of Type3::count
Return type of Child2::getIterator
Return type of Child3::getIterator
Type2
Type3
