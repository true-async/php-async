--TEST--
Two coroutines that compile while the error handler of each waits
--FILE--
<?php

use function Async\await;
use function Async\spawn;
use function Async\suspend;

$dir = sys_get_temp_dir() . '/async_compile_' . getmypid();
mkdir($dir);

spl_autoload_register(static function (string $class) {
    suspend();
    eval(str_starts_with($class, 'Base') ? "class $class { function is() { return '$class'; } }"
        : "class $class extends Base$class { function m(?int \$x) {} }");
    suspend();
});

$reports = 0;
$wait = static function () use (&$reports): bool {
    /* The one that began first is not the first to end. */
    for ($i = $reports++ % 3; $i < 4; $i++) {
        suspend();
    }

    return true;
};

/* The handler compiles and calls the autoloader, which waits and compiles too. */
$compile = static function () use (&$reports): bool {
    static $calls = 0;

    if ($calls < 4) {
        $class = 'FromHandler' . ++$calls;
        suspend();
        eval("return (new $class)->is();") === "Base$class" || print("wrong class\n");
    }

    $reports++;
    suspend();
    return true;
};

$throw = static function (int $level, string $message) use (&$reports): bool {
    $reports++;
    suspend();
    throw new ErrorException('thrown');
};

$code = static fn(string $id): string => <<<PHP
    class C$id {
        public \$list = ['key' => [1, '$id']];
        function method(int \$x = null, \$y = 1) { return \$this->list['key'][1] . \$y; }
    }
    function f$id(\$x = null, int \$y) {
        foreach ([1, 2] as \$value) {
            switch (\$value) { case 2: return \$y * \$value; }
        }
    }
    return (new C$id)->method() . ' ' . f$id(1, 21);
    PHP;

foreach (['wait' => $wait, 'compile' => $compile, 'throw' => $throw] as $name => $handler) {
    foreach (['eval', 'include'] as $how) {
        $ids = ["_{$name}_{$how}_1", "_{$name}_{$how}_2", "_{$name}_{$how}_3"];

        foreach ($ids as $id) {
            file_put_contents("$dir/$id.php", '<?php ' . $code($id));
        }

        set_error_handler($handler);
        $coroutines = [];

        foreach ($ids as $id) {
            $coroutines[] = spawn(static function () use ($how, $dir, $id, $code) {
                try {
                    return $how === 'eval' ? eval($code($id)) : include "$dir/$id.php";
                } catch (ErrorException $e) {
                    return $e->getMessage();
                }
            });
        }

        foreach ($coroutines as $coroutine) {
            echo await($coroutine), "\n";
        }

        restore_error_handler();
    }
}

echo $reports > 12 ? "reported\n" : "$reports reports\n";

array_map(unlink(...), glob("$dir/*.php"));
rmdir($dir);

?>
--EXPECT--
_wait_eval_11 42
_wait_eval_21 42
_wait_eval_31 42
_wait_include_11 42
_wait_include_21 42
_wait_include_31 42
_compile_eval_11 42
_compile_eval_21 42
_compile_eval_31 42
_compile_include_11 42
_compile_include_21 42
_compile_include_31 42
thrown
thrown
thrown
thrown
thrown
thrown
reported
