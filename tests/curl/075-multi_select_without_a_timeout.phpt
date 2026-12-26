--TEST--
Async curl: curl_multi_select() with a timeout of less than a millisecond does not wait for a transfer
--EXTENSIONS--
curl
--FILE--
<?php

use function Async\await;
use function Async\spawn;

$server = stream_socket_server('tcp://127.0.0.1:0');
$multi = curl_multi_init();
$transfer = curl_init('http://' . stream_socket_get_name($server, false) . '/');
curl_setopt($transfer, CURLOPT_RETURNTRANSFER, true);
/* What a call that waits for the transfer waits for. */
curl_setopt($transfer, CURLOPT_TIMEOUT, 10);
curl_multi_add_handle($multi, $transfer);

$script = static function () use ($multi): void {
    foreach ([0, 0.0004] as $timeout) {
        curl_multi_exec($multi, $running);
        var_dump(curl_multi_select($multi, $timeout) >= 0);
        curl_multi_exec($multi, $running);
        echo "running: $running\n";
    }
};
$script();
await(spawn($script));
?>
--EXPECT--
bool(true)
running: 1
bool(true)
running: 1
bool(true)
running: 1
bool(true)
running: 1
