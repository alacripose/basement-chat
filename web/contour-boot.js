import { loadContour, fillContours } from './contour.js';

await loadContour('./contour.json');
fillContours(document);
new ResizeObserver(() => fillContours(document)).observe(document.body);
