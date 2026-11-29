--TEST--
fclose() of a listening socket wakes every coroutine parked in stream_socket_accept()
--FILE--
<?php

require_once __DIR__ . '/close_helper.inc';

use function Async\spawn;
use function Async\await;
use function Async\delay;

$server = stream_socket_server('tcp://127.0.0.1:0');
$address = stream_socket_get_name($server, false);

$acceptors = [];
for ($i = 0; $i < 5; $i++) {
    $acceptors[] = spawn(fn () => @stream_socket_accept($server, 30));
}

delay(30);

$start = microtime(true);
var_dump(fclose($server));
foreach ($acceptors as $i => $acceptor) {
    show_result("accept $i", $acceptor);
}

var_dump(microtime(true) - $start < WOKEN_WITHIN);

$again = stream_socket_server('tcp://' . $address, $errno, $errstr);
echo 'rebound: ', var_export(is_resource($again), true), "\n";
echo "done\n";
?>
--EXPECT--
bool(true)
accept 0: false
accept 1: false
accept 2: false
accept 3: false
accept 4: false
bool(true)
rebound: true
done
