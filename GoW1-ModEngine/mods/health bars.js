// A health bar above every enemy near Kratos.
const near = mod.option('Shown within', { value: 400, min: 100, max: 1500, step: 50 });
const height = mod.option('Height above the feet', { value: 40, min: 20, max: 200, step: 5 });

on('frame', () => {
    for (const enemy of game.enemies()) {
        if (enemy.distanceTo(kratos) > near.value) continue;
        const [x, y, z] = enemy.pos, at = game.toScreen([x, y + height.value, z]);
        if (at) ui.bar(at[0] - 40, at[1], 80, 6, enemy.health / enemy.maxHealth, 0xc82814);
    }
});
