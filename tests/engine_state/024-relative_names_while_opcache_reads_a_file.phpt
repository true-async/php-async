--TEST--
Opcache: a relative name gives its own file while other coroutines read theirs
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

$archive = sys_get_temp_dir() . '/async_opcache_names_' . getmypid() . '.phar';
$phar = new Phar($archive);

for ($i = 1; $i <= 3; $i++) {
    $phar["name$i.php"] = "<?php return 'file $i';" . str_repeat("/* it takes a while to read */\n", 5000);
}

unset($phar);
set_include_path("phar://$archive");

$coroutines = [];

for ($i = 1; $i <= 3; $i++) {
    $coroutines[] = spawn(static fn() => include "name$i.php");
}

echo await($coroutines[0]), "\n";

for ($i = 1; $i <= 3; $i++) {
    echo "name$i.php is ", include "name$i.php", "\n";
}

foreach ($coroutines as $coroutine) {
    echo await($coroutine), "\n";
}

?>
--CLEAN--
<?php
array_map(unlink(...), glob(sys_get_temp_dir() . '/async_opcache_names_*.phar'));
?>
--EXPECT--
file 1
name1.php is file 1
name2.php is file 2
name3.php is file 3
file 1
file 2
file 3
