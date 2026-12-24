--TEST--
unserialize_callback_func that waits declares the class once for all coroutines
--INI--
unserialize_callback_func=declare_class
--FILE--
<?php

use function Async\{await, spawn, suspend};

require __DIR__ . '/../autoload/wait_until_blocked.inc';

$fails = 0;

function declare_class(string $class): void
{
    global $calls, $fails;
    $calls[] = $class;
    suspend();

    if ($fails-- > 0) {
        throw new Exception('refused');
    }

    if (class_exists($class)) {
        echo "declared already\n";
    }

    eval("class $class {}");
}

function together(array $classes): void
{
    global $calls;
    $calls = [];
    $coroutines = [];

    foreach ($classes as $class) {
        $coroutines[] = spawn(fn () => get_class(unserialize('O:' . strlen($class) . ":\"$class\":0:{}")));
    }

    echo implode(', ', array_map(outcome(...), $coroutines)), ' | ', implode(' ', $calls), "\n";
}

together(['One', 'one', 'Two', 'One']);
$fails = 1;
together(['Three', 'Three', 'Three']);
?>
--EXPECT--
'One', 'One', 'Two', 'One' | One Two
Exception: refused, 'Three', 'Three' | Three Three
