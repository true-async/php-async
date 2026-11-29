--TEST--
A listening socket closed under a parked accept frees its address before the acceptor runs
--FILE--
<?php

require_once __DIR__ . '/close_helper.inc';

use function Async\spawn;
use function Async\await;
use function Async\delay;

$server = stream_socket_server('tcp://127.0.0.1:0');
$address = stream_socket_get_name($server, false);

$acceptor = spawn(fn () => @stream_socket_accept($server, 30));
delay(30);

var_dump(fclose($server));

/* No suspension between the close and the bind: the acceptor has not run. */
$again = stream_socket_server('tcp://' . $address, $errno, $errstr);
echo 'rebound at once: ', var_export(is_resource($again), true), "\n";
show_result('accept', $acceptor);
echo "done\n";
?>
--EXPECT--
bool(true)
rebound at once: true
accept: false
done
