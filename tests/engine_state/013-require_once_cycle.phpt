--TEST--
Files that need each other, coroutines started by a file and a file that is the whole program do not wait for ever
--FILE--
<?php

use function Async\{await, spawn, suspend};

require __DIR__ . '/../autoload/wait_until_blocked.inc';

$dir = __DIR__ . '/013-require_once';
@mkdir($dir);
$write = fn (string $name, string $code) => file_put_contents("$dir/$name.php", "<?php\n$code");

/* Begins before there is any coroutine: those that run meanwhile come from it. */
$write('program', <<<'CODE'
    $state = new Async\FutureState();
    $handler = Async\spawn(function () use ($state) {
        $state->complete('handled ' . var_export(require_once __FILE__, true));
    });
    echo Async\await(new Async\Future($state)), "\n";
    CODE);
require_once "$dir/program.php";

$write('left', 'Async\suspend(); require_once __DIR__ . "/right.php"; if (true) { class Left {} }');
$write('right', 'Async\suspend(); require_once __DIR__ . "/left.php"; if (true) { class Right {} }');
$left = spawn(function () use ($dir) {
    require_once "$dir/left.php";

    return class_exists('Left');
});
$right = spawn(function () use ($dir) {
    require_once "$dir/right.php";

    return class_exists('Right');
});
echo outcome($left), ' ', outcome($right), "\n";
var_dump(class_exists('Left') && class_exists('Right'));

$write('awaits', <<<'CODE'
    $child = Async\spawn(fn () => require_once __FILE__);
    return 'child: ' . var_export(Async\await($child), true);
    CODE);
echo outcome(spawn(fn () => require_once "$dir/awaits.php")), "\n";

/* Serves until its handler is done, and nobody awaits the handler. */
$write('server', <<<'CODE'
    $value = null;
    Async\spawn(function () use (&$value) {
        $value = require_once __FILE__;
    });
    while ($value === null) {
        Async\suspend();
    }
    return 'handler: ' . var_export($value, true);
    CODE);
echo outcome(spawn(fn () => require_once "$dir/server.php")), "\n";

$write('fiber', <<<'CODE'
    $fiber = new Fiber(function () {
        Fiber::suspend(require_once __FILE__);
    });
    $value = $fiber->start();
    $fiber->resume();
    return var_export($value, true) . var_export(require_once __FILE__, true);
    CODE);
echo outcome(spawn(fn () => require_once "$dir/fiber.php")), "\n";
?>
--CLEAN--
<?php
array_map(unlink(...), glob(__DIR__ . '/013-require_once/*'));
rmdir(__DIR__ . '/013-require_once');
?>
--EXPECT--
handled true
true true
bool(true)
'child: true'
'handler: true'
'truetrue'
