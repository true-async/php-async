--TEST--
Autoload: the autoloader awaits a coroutine that needs the class
--FILE--
<?php

use Async\Scope;
use Async\TaskGroup;
use function Async\await;
use function Async\await_all;
use function Async\spawn;

require __DIR__ . '/wait_until_blocked.inc';

// The event loop stays alive: a cycle must be seen without a deadlock of the whole script.
$over = false;
$alive = spawn(static function () use (&$over): void {
    while (!$over) {
        Async\delay(1);
    }
});

$ways = [
    'await' => static fn(Closure $need): bool => await(spawn($need)),
    'await_late' => static function (Closure $need): bool {
        $coroutine = spawn($need);
        wait_until_blocked($coroutine);
        return await($coroutine);
    },
    'await_nested' => static fn(Closure $need): bool => await(spawn(static fn(): bool => await(spawn($need)))),
    'await_all' => static fn(Closure $need): bool => await_all([spawn($need), spawn(static fn() => null)])[0][0],
    'scope' => static function (Closure $need): bool {
        $scope = new Scope();
        $inner = Scope::inherit($scope);
        $coroutine = $inner->spawn($need);
        $scope->awaitCompletion(Async\timeout(60000));
        return $coroutine->getResult();
    },
    'group' => static function (Closure $need): bool {
        $group = new TaskGroup();
        $group->spawn($need);
        $group->close();
        return await($group->all())[0];
    },
    'group_completion' => static function (Closure $need): bool {
        $group = new TaskGroup();
        $result = null;
        $group->spawn(static function () use ($need, &$result): void { $result = $need(); });
        $group->close();
        $group->awaitCompletion();
        return $result;
    },
    'group_iteration' => static function (Closure $need): bool {
        $group = new TaskGroup();
        $group->spawn($need);
        $group->close();
        foreach ($group as [$result]) {
            return $result;
        }
    },
];

spl_autoload_register(static function (string $class) use ($ways): void {
    $found = $ways[$class](static fn(): bool => class_exists($class));
    echo $class, ': ', $found ? 'found' : 'turned away', ', ';
    eval("class $class { }");
});

foreach (array_keys($ways) as $class) {
    echo outcome(spawn(static fn(): bool => class_exists($class))), "\n";
}

$over = true;
await($alive);

?>
--EXPECT--
await: turned away, true
await_late: turned away, true
await_nested: turned away, true
await_all: turned away, true
scope: turned away, true
group: turned away, true
group_completion: turned away, true
group_iteration: turned away, true
