--TEST--
A coroutine of a shutdown function writes to a stream whose write a fatal error has interrupted
--FILE--
<?php

use function Async\spawn;
use function Async\await;

/* The interrupted write belongs to nobody after the fatal error: it neither
 * holds the stream's write side nor delays its close. */
class Stream
{
    public $context;

    public function stream_open($path, $mode, $options, &$opened): bool
    {
        return true;
    }

    public function stream_write(string $data): int
    {
        if ($data === 'fatal') {
            eval('class Stream {}');
        }

        echo "write $data\n";

        return strlen($data);
    }

    public function stream_close(): void
    {
        echo "stream_close\n";
    }
}

stream_wrapper_register('test', 'Stream');
$handle = fopen('test://', 'w');

register_shutdown_function(function () use ($handle) {
    echo "\n";
    echo "written: " . await(spawn(fn() => fwrite($handle, 'log'))) . "\n";
    echo "shutdown function ends\n";
});

fwrite($handle, 'fatal');

?>
--EXPECTF--
Fatal error: Cannot redeclare class Stream (previously declared in %s:%d) in %s on line %d

write log
written: 3
shutdown function ends
stream_close
