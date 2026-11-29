--TEST--
exit() right after closing streams that other coroutines are parked on shuts down cleanly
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

echo "closed\n";
exit(3);
?>
--EXPECT--
closed
