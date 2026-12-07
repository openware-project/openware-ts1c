/* The TS1C soldering iron on our own firmware (openware-ts1c): the app in place of its station. */

import { localStore, memoryStore } from '../../src/shell/storage.js';
import { createFakeTransport } from './fake.js';
import { NUS_SERVICE, NUS_RX, NUS_TX, NAME_PREFIX } from './protocol.js';
import { mountApp } from './ui/app.js';

const STYLE_URL = new URL('./style.css', import.meta.url).href;

let unmountApp = null;
let style = null;

/* The module's stylesheet, linked while it is mounted. */
function linkStyle() {
    style = document.createElement('link');
    style.rel = 'stylesheet';
    style.href = STYLE_URL;
    document.head.append(style);
}

export default {
    id: 'ts1c',
    name: 'TS1C soldering iron',
    uart: { service: NUS_SERVICE, rx: NUS_RX, tx: NUS_TX, namePrefix: NAME_PREFIX },
    /* fake.js's states, in the order the connect screen links them */
    demos: [
        { state: 'heat', label: 'heating' },
        { state: 'hold', label: 'holding' },
        { state: 'boost', label: 'boost' },
        { state: 'dock', label: 'in the dock' },
        { state: 'idle', label: 'rest' },
        { state: 'off', label: 'off' },
        { state: 'charge', label: 'charging' },
        { state: 'nolink', label: 'no iron' },
    ],

    mount(container, transport) {
        linkStyle();
        unmountApp = mountApp(container, transport, localStore);
    },

    unmount() {
        unmountApp?.();
        unmountApp = null;
        style?.remove();
        style = null;
    },

    /* ?demo=<state> (fake.js), with &screen=<0..7> for the home screen and &page=settings|pd|versions for a page. */
    demo(container, params) {
        const transport = createFakeTransport(params.get('demo'));

        if (transport === null) {
            return false;
        }
        linkStyle();
        unmountApp = mountApp(container, transport, memoryStore(), {
            screen: params.has('screen') ? Number(params.get('screen')) : null,
            page: params.get('page'),
        });
        return true;
    },
};
