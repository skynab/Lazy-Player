// The user guide, as HTML. See vite.config.ts.
declare module '*.md' {
  const html: string;
  export default html;
}
