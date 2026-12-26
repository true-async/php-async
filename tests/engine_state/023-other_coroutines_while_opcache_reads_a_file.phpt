--TEST--
Opcache: errors and declarations of a coroutine that runs while another one reads a file are its own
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

$archive = sys_get_temp_dir() . '/async_opcache_' . getmypid() . '.phar';
$phar = new Phar($archive);
$phar['file.php'] = '<?php function of_the_file() { return 1; } class OfTheFile {} return "file";'
    . str_repeat("/* it takes a while to read */\n", 20000);
unset($phar);

$reports = [];
$who = 'nobody';
set_error_handler(static function (int $level, string $message) use (&$reports, &$who): bool {
    $reports[] = "$who: $message";
    return true;
});

$is_read = false;
$rounds = 0;

$reader = spawn(static function () use ($archive, &$is_read, &$who) {
    $result = include "phar://$archive/file.php";
    $is_read = true;
    $who = 'reader';
    return $result;
});

$other = spawn(static function () use (&$is_read, &$rounds, &$who) {
    while (!$is_read) {
        if (++$rounds <= 3) {
            $who = 'other';
            echo $undefined;
            eval("function declared$rounds(int \$x = null, \$y) { return 'function $rounds'; } class Declared$rounds {}");
            $who = 'nobody';
        }

        suspend();
    }
});

echo await($reader), ' ', of_the_file(), ' ', get_class(new OfTheFile), "\n";
await($other);

echo $rounds > 3 ? "the other one has run\n" : "only $rounds rounds\n";
echo implode("\n", $reports), "\n";

for ($i = 1; $i <= 3; $i++) {
    echo function_exists("declared$i") ? ("declared$i")(1, 2) : 'no function', ' ',
        class_exists("Declared$i", false) ? 'class' : 'no class', "\n";
}

?>
--CLEAN--
<?php
array_map(unlink(...), glob(sys_get_temp_dir() . '/async_opcache_*.phar'));
?>
--EXPECT--
file 1 OfTheFile
the other one has run
other: Undefined variable $undefined
other: declared1(): Implicitly marking parameter $x as nullable is deprecated, the explicit nullable type must be used instead
other: Undefined variable $undefined
other: declared2(): Implicitly marking parameter $x as nullable is deprecated, the explicit nullable type must be used instead
other: Undefined variable $undefined
other: declared3(): Implicitly marking parameter $x as nullable is deprecated, the explicit nullable type must be used instead
function 1 class
function 2 class
function 3 class
