<script lang="ts" module>
  const paths = {
    play: 'M8 5v14l11-7z',
    pause: 'M7 5h4v14H7zM13 5h4v14h-4z',
    next: 'M6 5v14l9-7zM16 5h2.5v14H16z',
    previous: 'M18 5v14l-9-7zM5.5 5H8v14H5.5z',
    shuffle:
      'M16 4l5 4-5 4V9h-1.6L8.3 17H3v-2h4.3l6.1-8H16zM3 7h5.3l1.6 2.1-1.3 1.7L7.3 9H3zM12.1 13.2l1.3-1.7L14.7 15H16v-3l5 4-5 4v-3h-2.3z',
    repeat: 'M7 6h10a3 3 0 0 1 3 3v3h-2V9a1 1 0 0 0-1-1H7v3L2.5 7 7 3zM17 18H7a3 3 0 0 1-3-3v-3h2v3a1 1 0 0 0 1 1h10v-3l4.500 4L17 21z',
    volume: 'M4 9v6h4l5 4V5L8 9zM15.500 8.500a5 5 0 0 1 0 7v-7zM15.500 4.500a8.500 8.500 0 0 1 0 15v-2a6.500 6.500 0 0 0 0-11z',
    queue: 'M3 6h12v2H3zM3 11h12v2H3zM3 16h8v2H3zM17 11v9l6-4.500z',
    up: 'M12 7l7 7-1.500 1.500L12 10l-5.500 5.500L5 14z',
    down: 'M12 17l7-7-1.500-1.500L12 14 6.500 8.500 5 10z',
    close: 'M6.400 5L12 10.600 17.600 5 19 6.400 13.400 12 19 17.600 17.600 19 12 13.400 6.400 19 5 17.600 10.600 12 5 6.400z',
  };
  export type IconName = keyof typeof paths;
</script>

<script lang="ts">
  let { name, size = 22 }: { name: IconName; size?: number } = $props();
</script>

<svg viewBox="0 0 24 24" width={size} height={size} fill="currentColor" aria-hidden="true">
  <path d={paths[name]} />
</svg>
