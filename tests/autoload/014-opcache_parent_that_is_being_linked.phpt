--TEST--
Autoload: a file of opcache declares a class while another coroutine still links its parent
--INI--
opcache.enable=1
opcache.enable_cli=1
opcache.file_update_protection=0
--FILE--
<?php
/* opcache bound the class to the parent as it was, without what the parent inherits: the methods were missing for good. */

use function Async\spawn;

require __DIR__ . '/wait_until_blocked.inc';

$directory = sys_get_temp_dir() . '/async_autoload_014_' . getmypid();
mkdir($directory);

foreach ([
    'Child' => 'class Child extends Middle { function own() { return "own"; } }',
    'Middle' => 'class Middle extends Top { function middle() { return "middle"; } }',
    'Top' => 'class Top { public $property = "property"; function top() { return "top"; } }',
] as $class => $code) {
    file_put_contents("$directory/$class.php", "<?php $code");
    touch("$directory/$class.php", time() - 100);
}

$second = null;

spl_autoload_register(static function (string $class) use ($directory, &$second): void {
    if ($class === 'Top') {
        wait_until_blocked($second);
    }

    include "$directory/$class.php";
});

$first = spawn(static fn(): string => (new Middle())->top());
$second = spawn(static function () use ($directory): string {
    include "$directory/Child.php";
    $child = new Child();

    return implode(' ', [$child->own(), $child->middle(), $child->top(), $child->property, get_parent_class($child)]);
});
echo outcome($first), ', ', outcome($second), "\n";
array_map('unlink', glob("$directory/*"));
rmdir($directory);

?>
--EXPECT--
'top', 'own middle top property Middle'
