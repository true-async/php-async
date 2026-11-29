--TEST--
A connect in a coroutine moves on to the next address of the host when one refuses
--EXTENSIONS--
sockets
--SKIPIF--
<?php
require __DIR__ . '/multi_address_host.inc';

if (multi_address_host_addresses() === null) {
    die('skip the host does not resolve to two addresses this machine can listen on;'
        . ' set ASYNC_TEST_MULTI_ADDRESS_HOST to one that does');
}
?>
--FILE--
<?php

require __DIR__ . '/multi_address_host.inc';

use function Async\await;
use function Async\spawn;

$host = multi_address_host();
$addresses = multi_address_host_addresses();

// Only the last address listens: every one before it refuses.
$server = stream_socket_server('tcp://' . end($addresses) . ':0');
$port = parse_url('tcp://' . stream_socket_get_name($server, false), PHP_URL_PORT);

$connect = function () use ($host, $port) {
    // A refused loopback connect takes about two seconds on Windows, per address.
    $client = @stream_socket_client("tcp://$host:$port", $errno, $errstr, 10);

    return $client === false ? "failed: $errstr" : 'connected';
};

echo 'blocking: ', $connect(), "\n";
echo 'coroutine: ', await(spawn($connect)), "\n";

?>
--EXPECT--
blocking: connected
coroutine: connected
