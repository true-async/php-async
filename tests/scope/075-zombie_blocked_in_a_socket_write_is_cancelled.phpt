--TEST--
The last zombie coroutine is cancelled in a socket write that the peer does not read
--FILE--
<?php

use Async\Scope;
use function Async\delay;
use function Async\suspend;

$start = hrtime(true);

register_shutdown_function(function () use ($start) {
    echo "in time: ", (hrtime(true) - $start) / 1e9 < 5 ? "yes" : "no", "\n";
});

$pair = stream_socket_pair(PHP_OS_FAMILY === 'Windows' ? STREAM_PF_INET : STREAM_PF_UNIX, STREAM_SOCK_STREAM, 0);

$scope = (new Scope())->allowZombies();
$zombie = $scope->spawn(function () use ($pair) {
    fwrite($pair[0], "short");
    echo "short write done\n";

    try {
        // Far more than the socket buffers hold. A cancelled write also warns that it is incomplete.
        @fwrite($pair[0], str_repeat("x", 32 * 1024 * 1024));
        echo "long write done\n";
    } catch (\Async\AsyncCancellation $e) {
        echo $e->getMessage(), "\n";
    } finally {
        delay(10);
        echo "rolled back\n";
    }
});

while (!$zombie->isStarted()) {
    suspend();
}

$scope->dispose();
echo "main ends\n";
?>
--EXPECT--
short write done
main ends
Zombie coroutine cancelled: no active coroutines are left
rolled back
in time: yes
