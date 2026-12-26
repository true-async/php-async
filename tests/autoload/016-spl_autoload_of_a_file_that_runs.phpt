--TEST--
Autoload: spl_autoload() waits for a file that another coroutine runs
--FILE--
<?php

use function Async\await;
use function Async\spawn;

$directory = sys_get_temp_dir() . '/async_spl_autoload_' . getmypid();
mkdir($directory);
file_put_contents("$directory/thing.php", <<<'PHP'
    <?php
    for ($i = 0; $i < 1000 && !$GLOBALS['is_open']; $i++) {
        Async\suspend();
    }

    if (true) {
        class Thing {}
    }
    PHP);

set_include_path($directory);
spl_autoload_register();
$is_open = false;

$first = spawn(static fn() => require_once "$directory/thing.php");
$second = spawn(static fn() => get_class(new Thing()));
$third = spawn(static function () use (&$is_open) {
    /* The second one has asked for the class by now. */
    Async\suspend();
    $is_open = true;
});

var_dump(await($first));
echo await($second), "\n";

unlink("$directory/thing.php");
rmdir($directory);

?>
--EXPECT--
int(1)
Thing
