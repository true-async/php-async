--TEST--
A TaskGroup that is dropped, cancelled or disposed does not close the scope it was lent
--SKIPIF--
<?php
if (!function_exists("shell_exec")) echo "skip shell_exec() is not available";
if (getenv('TEST_PHP_EXECUTABLE') === false) echo "skip no php executable defined";
?>
--FILE--
<?php

use Async\Scope;
use Async\TaskGroup;
use function Async\await;
use function Async\delay;
use function Async\suspend;

// Each case runs in a process of its own: the job of one case would keep the others alive.
if (!isset($argv[1])) {
    $php = getenv('TEST_PHP_EXECUTABLE_ESCAPED') ?: escapeshellarg(getenv('TEST_PHP_EXECUTABLE'));

    foreach (['drop', 'cancel', 'dispose'] as $finish) {
        foreach (['healthy', 'failed'] as $state) {
            echo "$finish, $state: ", shell_exec("$php " . escapeshellarg(__FILE__) . " $finish $state"), "\n";
        }
    }

    return;
}

$scope = (new Scope())->allowZombies();
$job = $scope->spawn(function () {
    delay(100);
    echo "job stored";
});

while (!$job->isStarted()) {
    suspend();
}

if ($argv[2] === 'failed') {
    $failed = $scope->spawn(fn() => throw new \RuntimeException('boom'));

    while (!$failed->isCompleted()) {
        delay(1);
    }

    try {
        await($failed);
    } catch (\RuntimeException $e) {
    }
}

$group = new TaskGroup(2, null, $scope);
$group->spawn(fn() => 'loaded');
echo await($group->all())[0], ", ";

if ($argv[1] !== 'drop') {
    $group->{$argv[1]}();
}

unset($group);
?>
--EXPECT--
drop, healthy: loaded, job stored
drop, failed: loaded, job stored
cancel, healthy: loaded, job stored
cancel, failed: loaded, job stored
dispose, healthy: loaded, job stored
dispose, failed: loaded, job stored
