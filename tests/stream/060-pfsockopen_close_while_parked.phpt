--TEST--
pfsockopen() after closing a persistent socket under a parked read opens a fresh connection
--FILE--
<?php

require_once __DIR__ . '/close_helper.inc';

use function Async\spawn;
use function Async\await;

$server = stream_socket_server('tcp://127.0.0.1:0');
[$host, $port] = explode(':', stream_socket_get_name($server, false));

$first = pfsockopen($host, (int) $port);
$firstPeer = stream_socket_accept($server);
$reader = spawn(fn () => fread($first, 10));
wait_until_parked($reader);

$start = microtime(true);
var_dump(fclose($first));

/* The reader is still parked: the old connection must not be handed out again. */
$second = pfsockopen($host, (int) $port);
$secondPeer = stream_socket_accept($server, 5);
echo 'fresh connection: ', var_export(is_resource($secondPeer), true), "\n";
fwrite($secondPeer, "ping\n");
echo 'round trip: ', trim(fgets($second)), "\n";
show_result('first fread', $reader);
var_dump(microtime(true) - $start < WOKEN_WITHIN);
fclose($second);
echo "done\n";
?>
--EXPECT--
bool(true)
fresh connection: true
round trip: ping
first fread: false
bool(true)
done
