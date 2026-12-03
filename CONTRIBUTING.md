<h1>Contributing Plugins</h1>

<p>
  Thanks for contributing to the <strong>xfetch</strong> plugin ecosystem.
  This repository contains official plugins and the reference documentation for
  building new ones.
</p>

<h2>Workflow</h2>

<p>
  <strong>All contributions must target the <code>dev</code> branch.</strong>
  Fork the repository, check out <code>dev</code>, and open the pull request
  against <code>xfetch-cli/plugins:dev</code>. <code>main</code> is the release
  branch; pull requests opened against <code>main</code> will not be merged.
</p>


<ol>
  <li>Fork the repository, clone your fork and check out the <code>dev</code> branch.</li>
  <li>Create or update a plugin directory at the repository root.</li>
  <li>Run <code>cargo test --workspace</code>.</li>
  <li>
    Run the full CI locally before opening the PR:
    <code>bash scripts/ci.sh</code> (Linux/macOS) or <code>./scripts/ci.ps1</code>
    (Windows). The CI checks tests <strong>and</strong> the plugin standard.
  </li>
  <li>Document the plugin in its own <code>README.md</code> and in <a href="./README.md">README.md</a>.</li>
  <li>
    Update the <a href="./docs/compatibility.md">platform compatibility
    table</a> with the new plugin and its Linux/macOS/Windows support —
    required for every new or modified plugin.
  </li>
  <li>
    Open a pull request with usage details and any required external
    dependencies. PRs that fail CI are rejected.
  </li>
</ol>

<h2>Plugin Rules</h2>

<ul>
  <li>Use the binary naming convention <code>xfetch-plugin-&lt;name&gt;</code>.</li>
  <li>Keep plugins focused on a single responsibility.</li>
  <li>Write errors to stderr and exit with a non-zero status on failure.</li>
  <li>Prefer stable, actively maintained dependencies and keep them minimal.</li>
  <li>
    <strong>Every plugin MUST have a runtime limit.</strong> Wrap all work in
    <code>with_timeout</code> (from <code>xfetch_plugin_api</code>) with a
    <code>const BUDGET</code> that fits the plugin (local probes: ~2 s,
    network calls: 15–25 s) and respond with fallback lines when the budget
    elapses. A plugin without a timeout is rejected: it could hang xfetch
    forever. This is enforced by CI.
  </li>
</ul>

<h2>Protocol Guide</h2>

<p>
  The full protocol, discovery order, and testing workflow are documented in
  <a href="./docs/README.md">docs/README.md</a>.
</p>
