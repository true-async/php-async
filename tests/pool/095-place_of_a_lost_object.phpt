--TEST--
Pool: an object that is freed without release() gives its place back
--FILE--
<?php

use Async\Pool;
use function Async\await;
use function Async\delay;
use function Async\spawn;

final class Connection
{
    private static int $count = 0;

    public ?Connection $self = null;

    public function __construct(public readonly int $id = 0)
    {
        echo "connect ", ++self::$count, "\n";
    }

    public function __destruct()
    {
        echo "close\n";
    }
}

function state(Pool $pool): string
{
    return "active={$pool->activeCount()} idle={$pool->idleCount()}\n";
}

$pool = new Pool(factory: static fn() => new Connection(), max: 1);

echo "-- a coroutine forgets it while another one waits\n";
$waiter = null;
$loser = spawn(static function () use ($pool, &$waiter): void {
    $connection = $pool->acquire();
    $waiter = spawn(static function () use ($pool): void {
        $connection = $pool->acquire(5000);
        echo 'waiter: ', state($pool);
        $pool->release($connection);
    });
    delay(5);
});
await($loser);
await($waiter);
echo state($pool);

echo "-- somebody still has it\n";
$other = null;
await(spawn(static function () use ($pool, &$other): void {
    $other = $pool->acquire();
}));
echo state($pool);
var_dump($pool->tryAcquire());
$pool->release($other);
echo state($pool);

echo "-- the garbage collector frees it\n";
unset($other);
$connection = $pool->acquire();
$connection->self = $connection;
unset($connection);
echo state($pool);
gc_collect_cycles();
delay(5); // it runs in a coroutine of its own
echo state($pool);

echo "-- the pool goes first\n";
$connection = $pool->acquire();
unset($pool, $loser, $waiter);
gc_collect_cycles();
unset($connection);
echo "done\n";
?>
--EXPECT--
-- a coroutine forgets it while another one waits
connect 1
close
connect 2
waiter: active=1 idle=0
active=0 idle=1
-- somebody still has it
active=1 idle=0
NULL
active=0 idle=1
-- the garbage collector frees it
active=1 idle=0
close
active=0 idle=0
-- the pool goes first
connect 3
close
done
