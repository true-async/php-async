--TEST--
A refused connect in a coroutine closes the socket it opened
--SKIPIF--
<?php if (!is_dir('/proc/self/fd')) die('skip needs /proc/self/fd'); ?>
--FILE--
<?php

use function Async\await;
use function Async\delay;
use function Async\spawn;

// A port nothing listens on: bound, then closed.
$server = stream_socket_server('tcp://127.0.0.1:0');
$port = parse_url('tcp://' . stream_socket_get_name($server, false), PHP_URL_PORT);
fclose($server);

$descriptors = fn () => count(scandir('/proc/self/fd'));

// The reactor opens its own descriptors on first use.
await(spawn(fn () => delay(10)));
$before = $descriptors();

$refused = 0;

for ($i = 0; $i < 20; $i++) {
    $refused += await(spawn(function () use ($port) {
        return @stream_socket_client("tcp://127.0.0.1:$port", $errno, $errstr, 2) === false ? 1 : 0;
    }));
}

// The event loop closes a descriptor it polled once the event is gone.
await(spawn(fn () => delay(50)));

echo "refused: $refused of 20\n";
echo 'descriptors left open: ', $descriptors() - $before, "\n";

?>
--EXPECT--
refused: 20 of 20
descriptors left open: 0
