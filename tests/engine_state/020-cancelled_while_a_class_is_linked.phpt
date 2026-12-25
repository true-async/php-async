--TEST--
A cancellation that comes while the types of a class are autoloaded is thrown when the class is declared
--FILE--
<?php

use function Async\{await, protect, spawn};

require __DIR__ . '/../autoload/wait_until_blocked.inc';

class Base
{
}

class Creator
{
    public function make(): Base
    {
        return new Base();
    }

    public function copy(): Base
    {
        return new Base();
    }
}

function gate(): void
{
    global $gate, $opened;
    $gate = new Async\FutureState();
    $opened = new Async\Future($gate);
}

spl_autoload_register(function (string $class) {
    global $opened;
    await($opened);
    eval("class $class extends Base {}");
});

gate();
$first = spawn(function () {
    try {
        class UserCreator extends Creator
        {
            public function make(): User
            {
                return new User();
            }

            public function copy(): Order
            {
                return new Order();
            }
        }
    } finally {
        echo get_class(new UserCreator()->make()), "\n";
    }

    echo "not reached\n";
});
$second = spawn(fn () => get_class(new UserCreator()->copy()));
wait_until_blocked($first, $second);
$first->cancel(new Async\AsyncCancellation('stop'));
wait_until_blocked($first, $second);
$gate->complete(null);
echo outcome($first), ', ', outcome($second), "\n";

echo "inside protect()\n";
gate();
$first = spawn(function () {
    protect(function () {
        class ItemCreator extends Creator
        {
            public function make(): Item
            {
                return new Item();
            }
        }

        echo "declared\n";
    });
    echo "not reached\n";
});
wait_until_blocked($first);
$first->cancel(new Async\AsyncCancellation('stop'));
$gate->complete(null);
echo outcome($first), "\n";

echo "a parent: the class is not declared\n";
gate();
$first = spawn(function () {
    class Child extends Unknown
    {
    }
});
wait_until_blocked($first);
$first->cancel(new Async\AsyncCancellation('stop'));
echo outcome($first), ' ', var_export(class_exists('Child', false), true), "\n";
?>
--EXPECT--
User
Async\AsyncCancellation: stop, 'Order'
inside protect()
declared
Async\AsyncCancellation: stop
a parent: the class is not declared
Async\AsyncCancellation: stop false
