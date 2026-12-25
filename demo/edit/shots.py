"""The edit. cuts: (from s, to s, step) of the clip, step 'each': every picture once; say: (from, to, keys, words); camera:
(s, zoom, x, y). All in the clip's own time."""
SHOTS = [
    dict(title=2.5),
    dict(clip='dock', cuts=[(.3, 2.55, 1), (2.55, 3.05, 2), (3.05, 4.85, 1), (4.85, 5.9, 2), (5.9, 7.65, 1), (7.65, 8.7, 2), (8.7, 11.1, 1)],
         say=[(.3, 4.85, ['Shift', 'Drag'], 'Drop a window at an edge: it takes that half'), (4.85, 12, ['Shift', 'Drag'], 'Drop it on a window: the two share the space')]),
    dict(clip='resize', cuts=[(7.6, 12.5, 1)], say=[(7.5, 13, ['Drag'], 'Pull a border, and the neighbor follows')]),
    dict(clip='keys', camera=[(.6, 1, 960, 540), (1.2, 1.8, 900, 0), (1.45, 1.8, 900, 0), (2.2, 1, 960, 540)], cuts=[(.55, 2.3, 1), (2.3, 3.3, 2), (3.3, 7.4, 1), (7.4, 11.2, 1)],
         say=[(.4, 2.95, ['Click'], 'The < > buttons swap a window with its neighbor'), (2.95, 4.5, ['Win', 'Shift', '↓'], 'So do the arrow keys'), (4.5, 5.95, ['Win', 'Shift', '←'], 'So do the arrow keys'),
              (5.95, 7.4, ['Win', 'J'], 'Turn a split around'), (7.4, 12, ['Win', 'Ctrl', 'Z'], 'Undo, one move at a time')]),
    dict(clip='pages', cuts=[(.45, .85, 1), (.85, 2.2, 'each'), (2.2, 5.1, 1), (6.0, 6.2, 1), (6.2, 7.6, 'each'), (7.6, 9.6, 'each')],
         say=[(.4, 2.2, ['Win', 'Shift', 'Wheel'], 'Zoom out: the desktop has more than one page'), (2.2, 5.6, ['Drag'], 'Take a window to another page'), (5.6, 10, ['Win', 'Shift', 'Wheel'], 'Every page keeps its own layout')]),
    dict(clip='stage', cuts=[(.4, 3.0, 1), (3.0, 3.8, 2), (3.8, 13.9, 1)],
         say=[(.4, 3.9, [], 'Stage mode: one window up front, the rest live at the side'), (3.9, 7.95, ['Click'], 'Bring one forward'), (7.95, 10.35, ['Win', '→'], 'Step through them'), (10.35, 14.5, ['Win', 'Shift', 'L'], 'Switch to another layout')]),
    dict(clip='scenes', camera=[(.5, 1, 960, 540), (1.25, 1.7, 1900, 1000), (2.8, 1.7, 1900, 1000), (3.7, 1.9, 960, 515), (5.0, 1.9, 960, 515), (5.7, 1, 960, 540)], cuts=[(.3, 3.4, 1), (3.4, 4.2, 2), (4.2, 7.0, 1), (7.0, 7.7, 2), (7.7, 10.2, 1)],
         say=[(.3, 5.15, ['Click'], 'Save an arrangement as a scene, and pick it later'), (5.15, 11, [], 'Its apps come back, each in its place')]),
    dict(clip='settings', camera=[(.3, 1, 960, 540), (1.3, 1.45, 540, 430), (10, 1.45, 540, 430)], cuts=[(.2, 10, 1)], say=[(0, 10.2, [], 'One window for all the settings')]),
    dict(title=3.4, end=True),
]
