--TEST--
A connect in a coroutine moves on to the next address of the host when one refuses
--EXTENSIONS--
sockets
--SKIPIF--
<?php
$host = getenv('ASYNC_TEST_MULTI_ADDRESS_HOST') ?: 'localhost';
$addresses = [];

foreach (socket_addrinfo_lookup($host, null, ['ai_socktype' => SOCK_STREAM]) ?: [] as $info) {
    $addresses[] = socket_addrinfo_explain($info)['ai_addr']['sin_addr']
        ?? socket_addrinfo_explain($info)['ai_addr']['sin6_addr'];
}

if (count(array_unique($addresses)) < 2) {
    die("skip $host resolves to fewer than two addresses; set ASYNC_TEST_MULTI_ADDRESS_HOST to one that has two");
}
?>
--FILE--
<?php

use function Async\await;
use function Async\spawn;

$host = getenv('ASYNC_TEST_MULTI_ADDRESS_HOST') ?: 'localhost';
$addresses = [];

foreach (socket_addrinfo_lookup($host, null, ['ai_socktype' => SOCK_STREAM]) as $info) {
    $addr = socket_addrinfo_explain($info)['ai_addr'];
    $addresses[] = isset($addr['sin6_addr']) ? '[' . $addr['sin6_addr'] . ']' : $addr['sin_addr'];
}

$addresses = array_values(array_unique($addresses));

// Only the last address listens: every one before it refuses.
$server = stream_socket_server('tcp://' . end($addresses) . ':0', $errno, $errstr);
$port = parse_url('tcp://' . stream_socket_get_name($server, false), PHP_URL_PORT);

$connect = function () use ($host, $port) {
    $client = @stream_socket_client("tcp://$host:$port", $errno, $errstr, 2);

    return $client === false ? "failed: $errstr" : 'connected';
};

echo 'blocking: ', $connect(), "\n";
echo 'coroutine: ', await(spawn($connect)), "\n";

?>
--EXPECT--
blocking: connected
coroutine: connected
