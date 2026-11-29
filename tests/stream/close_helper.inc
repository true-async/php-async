<?php

/* Helpers for the tests where one coroutine closes a stream while another is
 * parked inside an operation on it. */

use function Async\await;

/** A connected TCP pair: [listening server, client end, accepted end]. */
function tcp_pair(): array
{
    $server = stream_socket_server('tcp://127.0.0.1:0');
    $client = stream_socket_client('tcp://' . stream_socket_get_name($server, false));
    $peer = stream_socket_accept($server);

    return [$server, $client, $peer];
}

/** A connected TLS pair over the test certificate: [server, client end, accepted end]. */
function tls_pair(): array
{
    $serverContext = stream_context_create(['ssl' => [
        'local_cert' => __DIR__ . '/ssl_test_cert.pem',
        'local_pk' => __DIR__ . '/ssl_test_key.pem',
        'verify_peer' => false,
        'allow_self_signed' => true,
    ]]);
    $server = stream_socket_server('ssl://127.0.0.1:0', $errno, $errstr,
        STREAM_SERVER_BIND | STREAM_SERVER_LISTEN, $serverContext);
    $address = 'ssl://' . stream_socket_get_name($server, false);
    $accept = Async\spawn(fn () => stream_socket_accept($server, 5));
    $clientContext = stream_context_create(['ssl' => [
        'verify_peer' => false,
        'verify_peer_name' => false,
        'allow_self_signed' => true,
    ]]);
    $client = stream_socket_client($address, $errno, $errstr, 5, STREAM_CLIENT_CONNECT, $clientContext);

    return [$server, $client, await($accept)];
}

/** Awaits the coroutine and prints its label with its result or exception. */
function show_result(string $label, $coroutine): void
{
    try {
        $shown = var_export(await($coroutine), true);
    } catch (\Throwable $e) {
        $shown = get_class($e) . ': ' . $e->getMessage();
    }

    echo $label, ': ', $shown, "\n";
}

/** Returns once each given coroutine has started and is suspended, so the
 * operations under test are parked. A fixed delay is not enough under
 * valgrind, where a coroutine may not even start within it. A coroutine that
 * completes instead never parked: that ends the test with a message, not a hang. */
function wait_until_parked(Async\Coroutine ...$coroutines): void
{
    do {
        Async\delay(5);

        foreach ($coroutines as $coroutine) {
            if ($coroutine->isCompleted()) {
                echo "a coroutine completed without parking\n";
                exit(1);
            }
        }

        $running = array_filter($coroutines,
            fn ($coroutine) => !$coroutine->isStarted() || !$coroutine->isSuspended());
    } while ($running !== []);
}

/* A parked operation is woken by the close itself, not by a timeout: the
 * tests park with timeouts of 5 s and more. */
const WOKEN_WITHIN = 1.0;
