--TEST--
Future: an exception whose trace holds its own Future is collected, with one report for each that nobody took
--INI--
zend.exception_ignore_args=0
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use Async\Scope;
use Async\TaskGroup;
use function Async\await;
use function Async\suspend;

function settle(): void
{
    for ($i = 0; $i < 5; $i++) {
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

function start(int $id): Order
{
    $order = new Order($id);
    $state = new FutureState();
    $order->job = (new Future($state))->map(static fn() => pay($order));
    $state->complete(1);
    settle();

    return $order;
}

function collect(): void
{
    gc_collect_cycles();
    settle();
}

$reported = [];
$scope = new Scope();
$scope->setExceptionHandler(static function ($scope, $coroutine, Throwable $e) use (&$reported): void {
    $reported[] = $e::class . ': ' . $e->getMessage();
});

// A destructor runs before anything is freed: only the map tells that the orders are gone.
$orders = new WeakMap();
await($scope->spawn(static function () use ($orders): void {
    for ($i = 1; $i <= 2000; $i++) {
        $order = start($i);
        $orders[$order] = true;
        unset($order);

        if ($i % 100 === 0) {
            collect();
        }
    }
}));
collect();
collect();
echo 'destroyed: ', Order::$destroyed, ', reported: ', count($reported), ', different: ',
    count(array_unique($reported)), ', left: ', count($orders), "\n";

echo "Taken by await\n";
$reported = [];
await($scope->spawn(static function (): void {
    $order = start(1);

    try {
        await($order->job);
    } catch (RuntimeException $e) {
        echo $e->getMessage(), "\n";
    }
}));
collect();
echo 'reported: ', count($reported), "\n";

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
    $holder->order = start(2);
    $holder->self = $holder;
}));
collect();
echo 'reported: ', count($reported), ', destroyed: ', Order::$destroyed, "\n";

echo "Failures of a group\n";

// No destructor: the collector destroys the failures before the CompositeException that holds them.
class Basket
{
    public ?Future $job = null;
}

function check(Basket $basket, int $id): never
{
    throw new RuntimeException("basket $id refused");
}

await($scope->spawn(static function (): void {
    $group = new TaskGroup();

    foreach ([4, 5] as $id) {
        $group->spawn(static function () use ($id): void {
            $basket = new Basket();
            $basket->job = $GLOBALS['all'];
            check($basket, $id);
        });
    }

    $GLOBALS['all'] = $group->all();
    settle();
}));
unset($all);
collect();
echo implode("\n", $reported), "\nend\n";

?>
--EXPECT--
destroyed: 2000, reported: 2000, different: 2000, left: 0
Taken by await
payment 1 refused
reported: 0
Taken by a destructor that the collector calls
destructor: payment 2 refused
reported: 0, destroyed: 2002
Failures of a group
Async\CompositeException: basket 4 refused, basket 5 refused
end
