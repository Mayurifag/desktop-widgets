export const readOutput = ({ output, error }) => {
  if (error || !output) return null;
  try {
    return JSON.parse(output);
  } catch {
    return null;
  }
};

export const panel = (heading, rows, { title, empty = "Unavailable" } = {}) => (
  <section>
    <h2 title={title}>{heading}</h2>
    {rows.length ? (
      <ul>
        {rows.map(([label, value, title = label], index) => (
          <li key={index}>
            <span className="label" title={title}>
              {label}
            </span>
            <span className="value">{value}</span>
          </li>
        ))}
      </ul>
    ) : (
      <span className="value">{empty}</span>
    )}
  </section>
);
