--TEST--
Future: an exception whose trace holds its own Future is collected, with one warning for each that nobody took
--INI--
zend.exception_ignore_args=0
--FILE--
<?php

use Async\Future;
use Async\FutureState;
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

// Counted in the log: the collector may work in a coroutine of its own, which has output buffers of its own.
$log = __DIR__ . '/054-exception_that_holds_its_future.log';
ini_set('error_log', $log);
ini_set('log_errors', 1);
ini_set('display_errors', 0);

for ($i = 1; $i <= 2000; $i++) {
    start($i);

    if ($i % 100 === 0) {
        collect();
    }
}

ini_set('log_errors', 0);
ini_set('display_errors', 1);
preg_match_all('/Unhandled exception in Future: payment (\d+) refused;/', file_get_contents($log), $matches);
echo 'destroyed: ', Order::$destroyed, ', reported: ', count($matches[1]), ', different: ',
    count(array_unique($matches[1])), "\n";

echo "Taken: no warning\n";
$order = start(1);

try {
    await($order->job);
} catch (RuntimeException $e) {
    echo $e->getMessage(), "\n";
}

unset($order, $e);
collect();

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

$order = start(2);
$holder = new Holder();
$holder->order = $order;
$holder->self = $holder;
unset($order, $holder);
collect();
echo 'destroyed: ', Order::$destroyed, "\n";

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

$group = new TaskGroup();

foreach ([4, 5] as $id) {
    $group->spawn(static function () use ($id): void {
        $basket = new Basket();
        $basket->job = $GLOBALS['all'];
        check($basket, $id);
    });
}

$all = $group->all();
settle();
unset($all, $group);
collect();

echo "Left for the end of the script\n";
$left = start(3);
unset($left);
echo "end\n";

?>
--CLEAN--
<?php
@unlink(__DIR__ . '/054-exception_that_holds_its_future.log');
?>
--EXPECTF--
destroyed: 2000, reported: 2000, different: 2000
Taken: no warning
payment 1 refused
Taken by a destructor that the collector calls
destructor: payment 2 refused
destroyed: 2002
Failures of a group

Warning: Future was never used; %s

Warning: Unhandled exception in Future: basket 4 refused, basket 5 refused; use catch() or ignore() to handle. Created at %s
Left for the end of the script
end

Warning: Future was never used; %s

Warning: Unhandled exception in Future: payment 3 refused; use catch() or ignore() to handle. Created at %s
