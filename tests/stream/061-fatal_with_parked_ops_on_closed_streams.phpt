--TEST--
A fatal error while operations are parked on streams already closed shuts down cleanly
--FILE--
<?php

require_once __DIR__ . '/close_helper.inc';

use function Async\spawn;
use function Async\await;
use function Async\delay;

[$server, $client, $peer] = tcp_pair();
$reader = spawn(fn () => fread($client, 10));
$acceptor = spawn(fn () => @stream_socket_accept($server, 30));
delay(30);

fclose($client);
fclose($server);

ini_set('memory_limit', '8M');
$tooBig = str_repeat('x', 64 << 20);
echo "not reached\n";
?>
--EXPECTF--
Fatal error: Allowed memory size of %d bytes exhausted%s
