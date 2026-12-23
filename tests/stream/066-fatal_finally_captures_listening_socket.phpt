--TEST--
A fatal error while a finally handler of the main coroutine holds the last reference to listening sockets
--EXTENSIONS--
openssl
--FILE--
<?php

use function Async\spawn;
use function Async\await;

await(spawn(static function (): void {}));

function hold(string $address, int $flags): void
{
    $server = stream_socket_server($address, $errno, $errstr, $flags);
    Async\current_coroutine()->finally(static function () use ($server): void {
        echo "finally\n";
    });
}

hold('tcp://127.0.0.1:0', STREAM_SERVER_BIND | STREAM_SERVER_LISTEN);
hold('udp://127.0.0.1:0', STREAM_SERVER_BIND);

register_shutdown_function(static fn () => print("process ends\n"));
echo "main fails\n";
trigger_error('fatal', E_USER_ERROR);
?>
--EXPECTF--
main fails

Deprecated: %s

Fatal error: fatal in %s on line %d
process ends
