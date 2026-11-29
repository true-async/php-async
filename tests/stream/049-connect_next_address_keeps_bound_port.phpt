--TEST--
A connect in a coroutine that moves on to the next address binds the same local port again
--EXTENSIONS--
sockets
--SKIPIF--
<?php
require __DIR__ . '/multi_address_host.inc';

if (multi_address_host_addresses(sameFamily: true) === null) {
    die('skip the host does not resolve to two addresses of one family this machine can listen on;'
        . ' set ASYNC_TEST_MULTI_ADDRESS_HOST to one that does');
}
?>
--FILE--
<?php

require __DIR__ . '/multi_address_host.inc';

use function Async\await;
use function Async\spawn;

$host = multi_address_host();
$addresses = multi_address_host_addresses(sameFamily: true);
$wildcard = str_starts_with($addresses[0], '[') ? '[::]' : '0.0.0.0';

// Only the last address listens: every one before it refuses.
$server = stream_socket_server('tcp://' . end($addresses) . ':0');
$port = parse_url('tcp://' . stream_socket_get_name($server, false), PHP_URL_PORT);

// A local port free right now.
$probe = stream_socket_server("tcp://$wildcard:0");
$bindPort = parse_url('tcp://' . stream_socket_get_name($probe, false), PHP_URL_PORT);
fclose($probe);

// The refused attempt's socket holds the port until it is closed, and the next address binds it again.
$localPort = await(spawn(function () use ($host, $port, $wildcard, $bindPort) {
    $context = stream_context_create(['socket' => ['bindto' => "$wildcard:$bindPort"]]);
    $client = @stream_socket_client("tcp://$host:$port", $errno, $errstr, 10, STREAM_CLIENT_CONNECT, $context);

    return $client === false
        ? "failed: $errstr"
        : parse_url('tcp://' . stream_socket_get_name($client, false), PHP_URL_PORT);
}));

var_dump($localPort === $bindPort);

?>
--EXPECT--
bool(true)
