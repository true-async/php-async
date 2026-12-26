--TEST--
Async curl: a transfer of curl_multi_exec() that is left unfinished does not keep the script, and goes on while a coroutine waits
--EXTENSIONS--
curl
--SKIPIF--
<?php
if (!function_exists('proc_open')) die('skip proc_open() not available');
?>
--FILE--
<?php
/* The server answers half a second after the request, in two parts. */
use Async\Future;
use Async\FutureState;
use function Async\await;
use function Async\delay;
use function Async\spawn;

$start = static function (string $address): array {
    $multi = curl_multi_init();
    $transfer = curl_init("http://$address/");
    curl_multi_add_handle($multi, $transfer);

    return [$multi, $transfer];
};
$scripts = [
    'left unfinished' => static function (string $address) use ($start): void {
        [$multi, $transfer] = $GLOBALS['handles'] = $start($address);
        curl_setopt($transfer, CURLOPT_WRITEFUNCTION, static fn() => print("must not be called\n"));
        curl_multi_exec($multi, $running);
        curl_multi_select($multi, 0.02);
        curl_multi_exec($multi, $running);
        echo "running: $running\n";
    },
    'its callback completes what the script waits for' => static function (string $address) use ($start): void {
        $state = new FutureState();
        [$multi, $transfer] = $start($address);
        curl_setopt($transfer, CURLOPT_WRITEFUNCTION, static function ($transfer, string $data) use ($state): int {
            $state->complete($data);

            return strlen($data);
        });
        curl_multi_exec($multi, $running);
        echo await(new Future($state)), "\n";
    },
];

if (isset($argv[1])) {
    register_shutdown_function(static function (): void {
        echo "shutdown function\n";
    });
    $scripts[$argv[1]]($argv[2]);

    return;
}

foreach (array_keys($scripts) as $name) {
    echo "-- $name\n";
    $server = stream_socket_server('tcp://127.0.0.1:0');
    $answer = spawn(static function () use ($server): void {
        $connection = stream_socket_accept($server, 30);
        delay(500);
        /* The script may be gone. */
        @fwrite($connection, "HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\n");
        delay(100);
        @fwrite($connection, 'body');
    });
    $began = hrtime(true);
    $extension = extension_loaded('curl') && !str_contains((string) shell_exec(escapeshellarg(PHP_BINARY) . ' -n -m'), 'curl')
        ? ['-d', 'extension_dir=' . ini_get('extension_dir'), '-d', 'extension=curl'] : [];
    $process = proc_open([PHP_BINARY, '-n', ...$extension, __FILE__, $name, stream_socket_get_name($server, false)],
        [1 => ['pipe', 'w'], 2 => ['redirect', 1]], $pipes);
    echo stream_get_contents($pipes[1]);
    echo 'status ', proc_close($process), "\n";

    if ($name === 'left unfinished') {
        echo $answer->isCompleted() ? "it has waited for the answer\n" : "it has ended before the answer\n";
    }

    await($answer);
}
?>
--EXPECT--
-- left unfinished
running: 1
shutdown function
status 0
it has ended before the answer
-- its callback completes what the script waits for
body
shutdown function
status 0
