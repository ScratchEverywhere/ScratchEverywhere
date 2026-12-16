class SECompatProbe {
    constructor() {
        this.hooks = new Map();
    }

    getInfo() {
        return {
            id: 'secompatprobe',
            name: 'SE Runtime Probe',
            blocks: [
                {
                    opcode: 'values',
                    blockType: Scratch.BlockType.REPORTER,
                    text: 'JS values probe',
                },
                {
                    opcode: 'arguments',
                    blockType: Scratch.BlockType.REPORTER,
                    text: 'JS argument [VALUE]',
                    arguments: {
                        VALUE: {type: Scratch.ArgumentType.NUMBER},
                    },
                },
                {
                    opcode: 'promise',
                    blockType: Scratch.BlockType.REPORTER,
                    text: 'JS Promise probe',
                },
                {
                    opcode: 'axis',
                    blockType: Scratch.BlockType.COMMAND,
                    text: 'probe stretch X [X] Y [Y]',
                    arguments: {
                        X: {type: Scratch.ArgumentType.NUMBER},
                        Y: {type: Scratch.ArgumentType.NUMBER},
                    },
                },
                {
                    opcode: 'scale',
                    blockType: Scratch.BlockType.REPORTER,
                    text: 'native drawable scale',
                },
                {
                    opcode: 'reset',
                    blockType: Scratch.BlockType.COMMAND,
                    text: 'restore stretch probe',
                },
            ],
        };
    }

    values(args, util) {
        try {
            const checks = [
                6 * 7 === 42,
                (2n ** 64n + 1n).toString() === '18446744073709551617',
                new Uint8Array([0, 127, 128, 255]).join(',') ===
                    '0,127,128,255',
                'Ω🚀'.length === 3 && Array.from('Ω🚀').length === 2,
                JSON.parse(JSON.stringify({ok: true, value: 42})).value === 42,
                new Map([['x', 7]]).get('x') === 7 &&
                    new Set([1, 1, 2]).size === 2,
                /probe/i.test('PROBE'),
                !!util.target,
                Scratch.vm.runtime.getTargetById(util.target.id) ===
                    util.target,
            ];
            return checks.every(Boolean)
                ? 'PASS'
                : 'FAIL:check=' + checks.indexOf(false);
        } catch (error) {
            return 'FAIL:' + String(error);
        }
    }

    arguments(args) {
        return Number(args.VALUE) === 42
            ? 'PASS'
            : 'FAIL:argument=' + args.VALUE;
    }

    async promise() {
        return (await Promise.resolve(42)) === 42 ? 'PASS' : 'FAIL:promise';
    }

    axis(args, util) {
        const target = util.target;
        if (!target) {
            throw new Error('missing sprite target');
        }
        const x = Number(args.X);
        const y = Number(args.Y);
        if (!Number.isFinite(x) || !Number.isFinite(y) || x <= 0 || y <= 0) {
            throw new Error('invalid probe scale');
        }
        let hook = this.hooks.get(target.id);
        if (!hook) {
            hook = {
                target,
                base: target._getRenderedDirectionAndScale.bind(target),
                x: 1,
                y: 1,
            };
            this.hooks.set(target.id, hook);
            target._getRenderedDirectionAndScale = function () {
                const base = hook.base();
                return {
                    direction: base.direction,
                    scale: [base.scale[0] * hook.x, base.scale[1] * hook.y],
                };
            };
        }
        hook.x = x / 100;
        hook.y = y / 100;
        // Triggers the real VM shim's native stretchX/stretchY update.
        target.setSize(100);
    }

    scale(args, util) {
        const drawable =
            Scratch.vm.renderer._allDrawables[util.target.drawableID];
        return drawable.scale
            .map((v) => Math.round(v * 1000) / 1000)
            .join(',');
    }

    reset(args, util) {
        const target = util.target;
        const hook = this.hooks.get(target.id);
        if (hook) {
            target._getRenderedDirectionAndScale = hook.base;
            this.hooks.delete(target.id);
            target.setSize(100);
        }
    }
}

Scratch.extensions.register(new SECompatProbe());
