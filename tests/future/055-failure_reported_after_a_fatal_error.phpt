--TEST--
Future: a failure that nobody took is reported in full after a fatal error, when no destructor runs
--INI--
zend.exception_ignore_args=0
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use function Async\suspend;

class Order
{
    public ?Future $job = null;

    public function __construct(public readonly int $id)
    {
    }
}

function pay(Order $order): never
{
    throw new RuntimeException("payment {$order->id} refused");
}

$order = new Order(7);
$state = new FutureState();
$order->job = (new Future($state))->map(static fn() => pay($order));
$state->complete(1);

for ($i = 0; $i < 5; $i++) {
    suspend();
}

unset($order, $state);
eval('interface Shape {} class Circle extends Shape {}');

?>
--EXPECTF--
Fatal error: Class Circle cannot extend interface Shape in %s on line %d

Warning: Uncaught RuntimeException: payment 7 refused in %s055-failure_reported_after_a_fatal_error.php:18
Stack trace:
#0 %s(23): pay(Object(Order))
#1 [internal function]: {closure:%s}(1)
#2 {main}
  thrown in %s on line 18
