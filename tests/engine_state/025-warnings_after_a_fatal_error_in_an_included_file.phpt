--TEST--
Warnings of a shutdown function after a fatal error of the compiler in an included file
--FILE--
<?php

$file = sys_get_temp_dir() . '/async_fatal_' . getmypid() . '.php';
file_put_contents($file, '<?php interface A {} class B extends A {}');

register_shutdown_function(static function () use ($file): void {
    unlink($file);
    echo $undefined;
    set_error_handler(static function (int $level, string $message): bool {
        echo "\nhandler: $message\n";
        return true;
    });
    echo $undefined;
});

include $file;

?>
--EXPECTF--
Fatal error: Class B cannot extend interface A in %s on line 1

Warning: Undefined variable $undefined in %s on line %d

handler: Undefined variable $undefined
