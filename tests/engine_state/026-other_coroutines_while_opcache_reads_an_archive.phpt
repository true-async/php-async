--TEST--
Opcache: errors of a coroutine that runs while another one opens and reads an archive that is a script are its own
--EXTENSIONS--
opcache
phar
--INI--
opcache.enable=1
opcache.enable_cli=1
opcache.file_update_protection=0
phar.readonly=0
--FILE--
<?php

use function Async\await;
use function Async\spawn;
use function Async\suspend;

$name = sys_get_temp_dir() . '/async_opcache_archive_' . getmypid();

/* In another process: an archive that this one has made is open already. */
$make = <<<'PHP'
    $stub = "<?php\n" . str_repeat("/* it takes a while to read */\n", 300) . 'return "stub"; __HALT_COMPILER();';
    foreach (['.phar', '.phar.tar', '.phar.zip'] as $extension) {
        $phar = new Phar($argv[1] . $extension);
        $phar['file.php'] = '<?php';
        $phar->setStub($stub);
    }
    PHP;
file_put_contents("$name.php", "<?php $make");
passthru(escapeshellarg(PHP_BINARY) . ' -n -d phar.readonly=0 ' . escapeshellarg("$name.php") . ' ' . escapeshellarg($name));
unlink("$name.php");

$who = 'nobody';
$reports = [];
set_error_handler(static function (int $level, string $message) use (&$reports, &$who): bool {
    $reports[] = "$who: $message";
    return true;
});

foreach (['.phar', '.phar.tar', '.phar.zip'] as $extension) {
    $is_read = false;
    $rounds = 0;
    $reader = spawn(static function () use ($name, $extension, &$is_read) {
        $result = include $name . $extension;
        $is_read = true;
        return $result;
    });
    $other = spawn(static function () use (&$is_read, &$rounds, &$who) {
        while (!$is_read) {
            if (++$rounds <= 2) {
                $who = 'other';
                echo $undefined;
                $who = 'nobody';
            }

            suspend();
        }
    });

    echo $extension, ' ', await($reader), "\n";
    await($other);
    echo $rounds > 2 ? "the other one has run\n" : "only $rounds rounds\n";
}

echo implode("\n", $reports), "\n";

?>
--CLEAN--
<?php
array_map(unlink(...), glob(sys_get_temp_dir() . '/async_opcache_archive_*'));
?>
--EXPECT--
.phar stub
the other one has run
.phar.tar stub
the other one has run
.phar.zip stub
the other one has run
other: Undefined variable $undefined
other: Undefined variable $undefined
other: Undefined variable $undefined
other: Undefined variable $undefined
other: Undefined variable $undefined
other: Undefined variable $undefined
