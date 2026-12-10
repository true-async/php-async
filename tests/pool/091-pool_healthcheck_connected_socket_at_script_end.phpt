--TEST--
Pool: the script ends while a healthcheck pool and a connected client socket are open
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

register_shutdown_function(fn () => print("process ends\n"));
echo "main ends\n";
?>
--EXPECT--
main ends
process ends
