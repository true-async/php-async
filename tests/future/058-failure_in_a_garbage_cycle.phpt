--TEST--
Future: the collector finds a failed Future in a cycle: the exception goes to its scope whole, and the cycle is freed
--INI--
zend.exception_ignore_args=0
--FILE--
<?php

use Async\Future;
use Async\Scope;
use function Async\await;
use function Async\suspend;

function settle(): void
{
    for ($i = 0; $i < 10; $i++) {
        suspend();
    }
}

class Order
{
    public static int $destroyed = 0;
    public ?Future $job = null;

    public function __construct(public readonly int $id)
    {
    }

    public function __destruct()
    {
        self::$destroyed++;
    }
}

function pay(Order $order): never
{
    throw new RuntimeException("payment {$order->id} refused");
}

function start(int $id, ?WeakMap $orders = null): void
{
    $order = new Order($id);

    if ($orders !== null) {
        $orders[$order] = true;
    }

    $order->job = Future::completed(1)->map(static fn() => pay($order));
    settle();
}

$reported = [];
$scope = new Scope();
$scope->setExceptionHandler(static function ($scope, $coroutine, Throwable $e) use (&$reported): void {
    $order = $e->getTrace()[0]['args'][0];
    $reported[] = "{$e->getMessage()} by {$e->getTrace()[0]['function']}() for {$order->id}";
});
$other = new Scope();
$other->setExceptionHandler(static function ($scope, $coroutine, Throwable $e): void {
    echo 'other scope: ', $e->getMessage(), "\n";
});

echo "The collector is started by another scope\n";
await($scope->spawn(static function (): void {
    start(1);
    start(2);
}));
await($other->spawn(static function (): void {
    try {
        gc_collect_cycles();
        settle();
        echo "no exception here\n";
    } catch (Throwable $e) {
        echo 'exception: ', $e->getMessage(), "\n";
    }
}));
sort($reported);
echo implode("\n", $reported), "\n";

echo "A thousand of them\n";
$reported = [];
Order::$destroyed = 0;
$orders = new WeakMap();
await($scope->spawn(static function () use ($orders): void {
    for ($i = 1; $i <= 1000; $i++) {
        start($i, $orders);

        if ($i % 100 === 0) {
            gc_collect_cycles();
            settle();
        }
    }
}));
gc_collect_cycles();
settle();
echo 'reported: ', count(array_unique($reported)), ' of ', count($reported), "\n";
$reported = [];
gc_collect_cycles();
settle();
// A destructor runs before anything is freed: only the map tells that the orders are gone.
echo 'destroyed: ', Order::$destroyed, ', left: ', count($orders), "\n";

echo "Taken by a destructor that the collector calls\n";

class Holder
{
    public ?Order $order = null;
    public ?Holder $self = null;

    public function __destruct()
    {
        try {
            await($this->order->job);
        } catch (RuntimeException $e) {
            echo 'destructor: ', $e->getMessage(), "\n";
        }
    }
}

await($scope->spawn(static function (): void {
    $holder = new Holder();
    $holder->self = $holder;
    $holder->order = new Order(3);
    $holder->order->job = Future::completed(1)->map(static fn() => pay($holder->order));
    settle();
}));
gc_collect_cycles();
settle();
echo 'reported: ', count($reported), "\n";

echo "Left for the end of the script\n";
// The scope and its handler are gone when the exceptions of the last cycles are thrown.
set_exception_handler(static function (Throwable $e): void {
    echo 'at the end: ', $e->getMessage(), "\n";
});
await($scope->spawn(static fn() => start(4)));
echo "end\n";

?>
--EXPECT--
The collector is started by another scope
no exception here
payment 1 refused by pay() for 1
payment 2 refused by pay() for 2
A thousand of them
reported: 1000 of 1000
destroyed: 1000, left: 0
Taken by a destructor that the collector calls
destructor: payment 3 refused
reported: 0
Left for the end of the script
end
at the end: payment 4 refused
