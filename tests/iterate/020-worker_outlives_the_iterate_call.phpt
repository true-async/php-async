--TEST--
iterate(): an uncaught exception ends the script while the source waits for its next item
--FILE--
<?php

use function Async\delay;
use function Async\iterate;
use function Async\spawn;

spawn(static function (): void {
    iterate((static function (): Generator {
        yield 1;
        delay(200);
        yield 2;
    })(), static function (int $item): void {
        echo "item $item\n";
    });
});
delay(10);
throw new RuntimeException('something else failed');

?>
--EXPECTF--
Fatal error: Uncaught RuntimeException: something else failed in %s:%d
Stack trace:
#0 {main}
  thrown in %s on line %d
