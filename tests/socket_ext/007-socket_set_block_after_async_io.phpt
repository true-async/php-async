--TEST--
socket_set_nonblock() and socket_set_block() after async I/O keep a later socket_write() from blocking the thread
--SKIPIF--
<?php
if (!extension_loaded('sockets')) {
    die('skip sockets extension not available');
}
?>
--FILE--
<?php

require_once __DIR__ . '/../stream/close_helper.inc';

use function Async\spawn;
use function Async\await;

$server = stream_socket_server('tcp://127.0.0.1:0');
[$host, $port] = explode(':', stream_socket_get_name($server, false));

$socket = socket_create(AF_INET, SOCK_STREAM, SOL_TCP);
var_dump(socket_connect($socket, $host, (int) $port));
$peer = stream_socket_accept($server);

/* The first async write switches the OS socket to non-blocking mode. */
var_dump(await(spawn(fn () => socket_write($socket, 'x'))));

socket_set_nonblock($socket);
socket_set_block($socket);

/* The peer never reads. A write that blocked in send() would stop the whole
 * thread, and the main coroutine would never get past the wait below. */
$writer = spawn(function () use ($socket) {
    $chunk = str_repeat('w', 64 << 10);

    for ($written = 0; $written < (64 << 20); $written += $result) {
        $result = @socket_write($socket, $chunk);

        if (!$result) {
            return $result;
        }
    }

    return 'buffer never filled';
});

wait_until_parked($writer);
echo "main coroutine runs while the writer is parked\n";

$writer->cancel();
show_result('writer', $writer);
echo "done\n";
?>
--EXPECT--
bool(true)
int(1)
main coroutine runs while the writer is parked
writer: Async\AsyncCancellation: Coroutine cancelled
done
