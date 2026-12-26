--TEST--
Output Buffer: a callback at the end of a coroutine waits for another coroutine
--INI--
default_socket_timeout=5
--FILE--
<?php
/* It runs in the coroutine that ends. A read that blocked the thread would wait for the time limit. */
use function Async\await;
use function Async\spawn;

$domain = PHP_OS_FAMILY === 'Windows' ? STREAM_PF_INET : STREAM_PF_UNIX;
[$reader, $writer] = stream_socket_pair($domain, STREAM_SOCK_STREAM, STREAM_IPPROTO_IP);
$read = null;

$ends = spawn(static function () use ($reader, &$read): void {
    ob_start(static function (string $buffer) use ($reader, &$read): string {
        $read = fgets($reader);

        return "[$buffer]";
    });
    echo 'text';
});
spawn(static function () use ($writer): void {
    fwrite($writer, "from another coroutine\n");
});

await($ends);
echo "\n";
var_dump($read);
?>
--EXPECT--
[text]
string(23) "from another coroutine
"
