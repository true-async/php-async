--TEST--
Scope: the finally() handler of a scope cancelled twice runs when a TaskGroup or a child scope in it still reports an error
--FILE--
<?php
/*
 * The group holds its scope while its own finally() handler runs, and reports its unread errors when
 * it goes. That cancels the scopes above, a handler of theirs that waits to run included.
 */
use Async\Scope;
use Async\TaskGroup;
use function Async\await;
use function Async\delay;
use function Async\suspend;

function say(string $line): Closure
{
    return static function () use ($line): void {
        echo $line, "\n";
    };
}

$work = static function (): void {
    $group = new TaskGroup();
    $group->finally(say('finally of the group'));
    $group->spawn(static function (): void {
        try {
            delay(5000);
        } finally {
            delay(2);
            echo "task is over\n";
        }
    });
    await($group->all());
};

echo "-- twice\n";
$scope = new Scope();
$scope->finally(say('finally of the scope'));
$scope->spawn($work);
suspend();
suspend();
$scope->cancel();
$scope->cancel();
$scope->awaitAfterCancellation();
delay(300);
var_dump($scope->isClosed());

echo "-- the child, then the parent, with another child beside\n";
$parent = new Scope();
$parent->finally(say('finally of the parent'));
$idle = Scope::inherit($parent);
$child = Scope::inherit($parent);
$child->finally(say('finally of the child'));
$child->spawn($work);
suspend();
suspend();
$child->cancel();
$parent->cancel();
delay(300);
var_dump($parent->isClosed());

echo "-- the object of the parent goes\n";
(static function () use ($work): void {
    $parent = new Scope();
    $parent->finally(say('finally of the parent'));
    $child = Scope::inherit($parent);
    $child->spawn($work);
    suspend();
    suspend();
    $child->cancel();
})();
delay(300);

echo "-- a hold under a scope that was not cancelled itself\n";
$top = new Scope();
$top->finally(say('finally of the top'));
$middle = Scope::inherit($top);
$idle = Scope::inherit($middle);
$group = await($middle->spawn(static fn() => new TaskGroup()));
$middle->spawn(static function (): void {
    try {
        delay(5000);
    } finally {
        delay(5);
    }
});
suspend();
$top->cancel();
$top->cancel();
$top->awaitAfterCancellation();
var_dump($top->isClosed());
unset($group);
delay(300);
var_dump($top->isClosed());

echo "-- the handler holds the group\n";
$handlers = 0;
for ($i = 0; $i < 20; $i++) {
    (static function () use (&$handlers): void {
        $scope = new Scope();
        $scope->spawn(static function () use ($scope, &$handlers): void {
            $group = new TaskGroup();
            $scope->finally(static function () use ($group, &$handlers): void {
                $group->cancel();
                $handlers++;
            });
            try {
                delay(5000);
            } finally {
                delay(1);
            }
        });
        suspend();
        $scope->cancel();
        $scope->cancel();
        $scope->awaitAfterCancellation();
    })();
}
delay(300);
var_dump($handlers);

echo "-- the handler of a child throws\n";
$root = new Scope();
$root->setChildScopeExceptionHandler(static function (Scope $scope, $coroutine, Throwable $e): void {
    echo "reported: {$e->getMessage()}\n";
});
$parent = Scope::inherit($root);
$parent->finally(say('finally of the parent'));
$child = Scope::inherit($parent);
$child->finally(static fn() => throw new RuntimeException('from the child'));
$child->spawn(static function (): void {
    try {
        delay(5000);
    } finally {
        delay(5);
    }
});
suspend();
$parent->cancel();
$parent->cancel();
delay(300);
var_dump($parent->isClosed());

echo "-- the handler of a child suspends\n";
$parent = new Scope();
$parent->finally(say('finally of the parent'));
$child = Scope::inherit($parent);
$child->finally(static function (): void {
    delay(5);
    echo "finally of the child\n";
});
$child->spawn(static function (): void {
    try {
        delay(5000);
    } finally {
        delay(5);
    }
});
suspend();
$parent->cancel();
$parent->cancel();
delay(300);
?>
--EXPECT--
-- twice
task is over
finally of the group
finally of the scope
bool(true)
-- the child, then the parent, with another child beside
task is over
finally of the group
finally of the child
finally of the parent
bool(true)
-- the object of the parent goes
task is over
finally of the group
finally of the parent
-- a hold under a scope that was not cancelled itself
bool(false)
finally of the top
bool(true)
-- the handler holds the group
int(20)
-- the handler of a child throws
reported: from the child
finally of the parent
bool(true)
-- the handler of a child suspends
finally of the child
finally of the parent
