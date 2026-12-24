--TEST--
Thread: an autoloader, called for the result of a thread, drops the last reference to the Thread
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!function_exists('Async\spawn_thread')) die('skip spawn_thread not available');
?>
--FILE--
<?php

use function Async\delay;
use function Async\spawn_thread;

$loaded = false;
$waits = false;

spl_autoload_register(static function (string $class) use (&$loaded, &$waits): void {
    echo "autoload $class\n";
    $GLOBALS['thread'] = null;
    gc_collect_cycles();
    $waits && delay(5);
    eval("class $class { public \$list; public function __destruct() { echo \"destroy $class\\n\"; } }");
    $loaded = true;
});

foreach (['Quick', 'Slow'] as $class) {
    $thread = spawn_thread(static function () use ($class): object {
        eval("class $class { public \$list = [1, 2, 3]; }");

        return new $class();
    });

    while (!$loaded) {
        delay(1);
    }

    $loaded = false;
    $waits = true;
    var_dump($thread);
}

?>
--EXPECT--
autoload Quick
destroy Quick
NULL
autoload Slow
destroy Slow
NULL
