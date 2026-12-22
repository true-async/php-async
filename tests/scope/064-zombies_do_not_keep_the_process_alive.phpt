--TEST--
Zombie coroutines are cancelled once no active coroutine is left, whatever they wait for
--FILE--
<?php

use Async\Scope;
use function Async\delay;
use function Async\suspend;

$start = hrtime(true);

register_shutdown_function(function () use ($start) {
    echo "in time: ", (hrtime(true) - $start) / 1e9 < 5 ? "yes" : "no", "\n";
});

$log = [];

$run = function (Scope $scope, string $name, \Closure $wait) use (&$log) {
    return $scope->spawn(function () use ($name, $wait, &$log) {
        try {
            $wait();
            $log[$name][] = "completed";
        } catch (\Async\AsyncCancellation $e) {
            $log[$name][] = $e->getMessage();
        } finally {
            // The cancellation is delivered once: cleanup may wait.
            delay(10);
            $log[$name][] = "cleaned up";
        }
    });
};

$pair = stream_socket_pair(PHP_OS_FAMILY === 'Windows' ? STREAM_PF_INET : STREAM_PF_UNIX, STREAM_SOCK_STREAM, 0);

$timed = (new Scope())->allowZombies();
$run($timed, "disposeAfterTimeout", fn() => delay(10000));
$timed->disposeAfterTimeout(50);

$inherited = Scope::inherit();
$second = $run($inherited, "inherited", fn() => delay(10000));

$reading = (new Scope())->allowZombies();
$third = $run($reading, "socket", fn() => fread($pair[0], 1));

while (!$second->isStarted() || !$third->isStarted()) {
    suspend();
}

$inherited->dispose();
$reading->disposeSafely();

register_shutdown_function(function () use (&$log) {
    ksort($log);

    foreach ($log as $name => $lines) {
        echo $name, ": ", implode(", ", $lines), "\n";
    }
});

echo "main ends\n";
?>
--EXPECT--
main ends
in time: yes
disposeAfterTimeout: Zombie coroutine cancelled: no active coroutines are left, cleaned up
inherited: Zombie coroutine cancelled: no active coroutines are left, cleaned up
socket: Zombie coroutine cancelled: no active coroutines are left, cleaned up
