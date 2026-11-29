--TEST--
fclose() of a user-wrapper stream while its stream_stat() or stream_lock() is parked
--FILE--
<?php

require_once __DIR__ . '/close_helper.inc';

use function Async\spawn;
use function Async\delay;

/* fclose() is refused while a userspace read or write is parked (io/104-106).
 * stat and lock are not guarded: the close goes through, and the wrapper object
 * must outlive the parked call. */
final class SlowWrapper
{
    public $context;
    public static int $closed = 0;

    public function stream_open($path, $mode, $options, &$opened): bool
    {
        return true;
    }

    public function stream_stat()
    {
        delay(300);

        return ['size' => 3];
    }

    public function stream_lock($operation): bool
    {
        delay(300);

        return true;
    }

    public function stream_close(): void
    {
        self::$closed++;
    }
}

stream_wrapper_register('slow', SlowWrapper::class);

$calls = [
    'fstat' => fn ($handle) => fstat($handle),
    'flock' => fn ($handle) => flock($handle, LOCK_EX),
];

foreach ($calls as $name => $call) {
    SlowWrapper::$closed = 0;
    $handle = fopen('slow://x', 'r+');
    $parked = spawn(function () use ($call, $handle) {
        $result = $call($handle);

        return is_array($result) || is_bool($result);
    });
    wait_until_parked($parked);

    var_dump(fclose($handle));
    show_result("$name ended", $parked);
    echo "$name stream_close calls: ", SlowWrapper::$closed, "\n";
}

echo "done\n";
?>
--EXPECT--
bool(true)
fstat ended: true
fstat stream_close calls: 1
bool(true)
flock ended: true
flock stream_close calls: 1
done
