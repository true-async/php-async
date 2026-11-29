--TEST--
exit() right after closing streams that other coroutines are parked on shuts down cleanly
--FILE--
<?php

require_once __DIR__ . '/close_helper.inc';

use function Async\spawn;
use function Async\await;

[$server, $client, $peer] = tcp_pair();
$reader = spawn(fn () => fread($client, 10));
$acceptor = spawn(fn () => @stream_socket_accept($server, 30));
wait_until_parked($reader, $acceptor);

fclose($client);
fclose($server);

echo "closed\n";
exit(3);
?>
--EXPECT--
closed
