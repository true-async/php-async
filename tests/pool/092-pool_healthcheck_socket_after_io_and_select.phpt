--TEST--
Pool: the script ends after socket reads, writes and stream_select() with a healthcheck pool open
--FILE--
<?php

use Async\Pool;

$pool = new Pool(
    factory: fn () => new stdClass(),
    healthcheck: fn (object $r): bool => true,
    max: 1,
    healthcheckInterval: 100,
);

$server = stream_socket_server('tcp://127.0.0.1:0', $errno, $errstr);
$client = stream_socket_client('tcp://' . stream_socket_get_name($server, false), $errno, $errstr, 2);
$peer = stream_socket_accept($server, 2);

fwrite($client, "ping\n");
echo fgets($peer);
fwrite($peer, "pong\n");
echo fgets($client);

$read = [$client, $peer];
$write = $except = null;
echo "ready: ", stream_select($read, $write, $except, 0, 10000), "\n";

register_shutdown_function(fn () => print("process ends\n"));
echo "main ends\n";
?>
--EXPECT--
ping
pong
ready: 0
main ends
process ends
