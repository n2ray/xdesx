// Install before loading the dedicated Aquarium test page using CDP.
// Sample one animation callback in 16. Queries are read only when available.
(() => {
    const nativeRaf = window.requestAnimationFrame.bind(window);
    const state = {running: false, callbacks: 0, cpuWall: [], gpu: [], invalid: 0};
    let timer, pending;
    function makeTimer() {
        const canvas = document.querySelector('canvas');
        if (!canvas || typeof g_fishTable === 'undefined') return null;
        // Only look up an already-created context after the benchmark has started.
        const gl = canvas.getContext('webgl2') || canvas.getContext('webgl');
        if (!gl) return null;
        const modern = gl instanceof WebGL2RenderingContext;
        const ext = gl.getExtension(modern ? 'EXT_disjoint_timer_query_webgl2' : 'EXT_disjoint_timer_query');
        if (!ext) return null;
        return {
            begin() {
                const q = modern ? gl.createQuery() : ext.createQueryEXT();
                if (modern) gl.beginQuery(ext.TIME_ELAPSED_EXT, q);
                else ext.beginQueryEXT(ext.TIME_ELAPSED_EXT, q);
                return q;
            },
            end() {
                if (modern) gl.endQuery(ext.TIME_ELAPSED_EXT);
                else ext.endQueryEXT(ext.TIME_ELAPSED_EXT);
            },
            ready(q) {
                return modern ? gl.getQueryParameter(q, gl.QUERY_RESULT_AVAILABLE) :
                    ext.getQueryObjectEXT(q, ext.QUERY_RESULT_AVAILABLE_EXT);
            },
            result(q) {
                return (modern ? gl.getQueryParameter(q, gl.QUERY_RESULT) :
                    ext.getQueryObjectEXT(q, ext.QUERY_RESULT_EXT)) / 1e6;
            },
            disjoint: () => gl.getParameter(ext.GPU_DISJOINT_EXT),
            drop(q) { if (modern) gl.deleteQuery(q); else ext.deleteQueryEXT(q); }
        };
    }
    state.raf = nativeRaf;
    window.xdesxSample = state;
    window.requestAnimationFrame = cb => nativeRaf(t => {
        if (!state.running) return cb(t);
        if (timer === undefined) timer = makeTimer();
        if (pending) {
            const invalid = timer.disjoint();
            if (invalid || timer.ready(pending)) {
                if (invalid) state.invalid++;
                else state.gpu.push(timer.result(pending));
                timer.drop(pending);
                pending = null;
            }
        }
        if (++state.callbacks % 16 || pending) return cb(t);
        const query = timer && timer.begin();
        const before = performance.now();
        try { return cb(t); }
        finally {
            state.cpuWall.push(performance.now() - before);
            if (query) { timer.end(); pending = query; }
        }
    });
})();
